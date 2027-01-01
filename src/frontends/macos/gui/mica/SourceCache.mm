#import "SourceCache.h"
#import <ImageIO/ImageIO.h>
#include "../../../../engine/common/image_limits.hpp"
#include <atomic>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <list>
#include <memory>
#include <mutex>
#include <sys/stat.h>
#include <type_traits>
#include <unistd.h>

namespace {
using namespace mica::gsc;
using Clock = std::chrono::steady_clock;
constexpr auto idle = std::chrono::seconds(60);
constexpr size_t inputLimit = 192u << 20;
constexpr size_t cacheLimit = 24u << 20;
constexpr size_t maxEdge = 1440;

struct Request {
    const ReadOptions& options;
    const std::atomic<uint64_t>& generation;
    uint64_t ticket;
    void checkpoint() const {
        options.checkpoint();
        if (generation.load() != ticket) throw Cancelled();
    }
};

// Bound transient input and decoder storage to one operation. Waiting readers
// can observe cancellation while the current worker is inside ImageIO.
struct DecodeSlot {
    dispatch_semaphore_t gate;
    DecodeSlot(dispatch_semaphore_t worker, const Request& request) : gate(worker) {
        while (dispatch_semaphore_wait(gate,dispatch_time(DISPATCH_TIME_NOW,50*NSEC_PER_MSEC)))
            request.checkpoint();
    }
    ~DecodeSlot() { dispatch_semaphore_signal(gate); }
    DecodeSlot(const DecodeSlot&) = delete;
    DecodeSlot& operator=(const DecodeSlot&) = delete;
};

struct Source {
    int fd;
    explicit Source(NSURL *url) {
        const char *path = url.isFileURL ? url.fileSystemRepresentation : nullptr;
        check(path, "请选择本地图片。");
        fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
        check(fd >= 0, "无法打开源图片。");
    }
    ~Source() { close(fd); }
    Source(const Source&) = delete;
    Source& operator=(const Source&) = delete;
    struct stat info() const {
        struct stat s{};
        check(fstat(fd,&s) == 0 && S_ISREG(s.st_mode) && s.st_size > 0, "源图片为空或不可读取。");
        return s;
    }
};

bool sameFile(const struct stat& a, const struct stat& b) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

bool sameVersion(const struct stat& a, const struct stat& b) {
    return sameFile(a,b) && a.st_size == b.st_size &&
        a.st_mtimespec.tv_sec == b.st_mtimespec.tv_sec && a.st_mtimespec.tv_nsec == b.st_mtimespec.tv_nsec &&
        a.st_ctimespec.tv_sec == b.st_ctimespec.tv_sec && a.st_ctimespec.tv_nsec == b.st_ctimespec.tv_nsec;
}

struct Entry {
    struct stat version;
    NSImage *__strong thumbnail;
    size_t bytes;
};

template<class T>
auto owned(T value) {
    check(value != nullptr, "无法读取图片缩略图。");
    return std::unique_ptr<std::remove_pointer_t<T>,decltype(&CFRelease)>(value,CFRelease);
}

auto readInput(int fd, size_t n, const Request& request) {
    auto data = std::unique_ptr<Byte[]>(new Byte[n]);
    for (size_t at = 0; at < n;) {
        request.checkpoint();
        ssize_t count = read(fd,data.get()+at,std::min<size_t>(n-at,1u<<20));
        if (count < 0 && errno == EINTR) continue;
        check(count > 0, "读取源图片失败。");
        at += size_t(count);
    }
    request.checkpoint();
    auto provider = owned(CGDataProviderCreateWithData(data.get(),data.get(),n,
        [](void *owner,const void *,size_t) { delete[] static_cast<Byte *>(owner); }));
    data.release();
    return provider;
}

Entry decode(int fd, const struct stat& version, const Request& request) {
    size_t n = size_t(version.st_size);
    auto data = readInput(fd,n,request);
    NSDictionary *uncached = @{(__bridge NSString *)kCGImageSourceShouldCache:@NO};
    auto opts = (__bridge CFDictionaryRef)uncached;
    auto source = owned(CGImageSourceCreateWithDataProvider(data.get(),opts));
    check(CGImageSourceGetCount(source.get()) && CGImageSourceGetStatus(source.get()) == kCGImageStatusComplete,
          "源图片不完整。");
    auto properties = owned(CGImageSourceCopyPropertiesAtIndex(source.get(),0,opts));
    NSDictionary *fields = (__bridge NSDictionary *)properties.get();
    size_t w = [fields[(__bridge NSString *)kCGImagePropertyPixelWidth] unsignedLongLongValue];
    size_t h = [fields[(__bridge NSString *)kCGImagePropertyPixelHeight] unsignedLongLongValue];
    size_t depth = [fields[(__bridge NSString *)kCGImagePropertyDepth] unsignedLongLongValue];
    check(shlimit::dimensions(w,h), "图片尺寸无效或超过限制。");
    // Some ImageIO readers may materialize a full frame even for thumbnails.
    // Bound that fallback before requesting pixels, including high bit depths.
    size_t pixelBytes = !depth || depth > 16 ? 16 : (depth > 8 ? 8 : 4);
    if (w*h > std::min(request.options.maxBytes,inputLimit)/pixelBytes || !shlimit::fits(w,h,n)) throw BudgetError("图片解码超过内存预算。");
    request.checkpoint();
    NSDictionary *settings = @{
        (__bridge NSString *)kCGImageSourceCreateThumbnailFromImageAlways:@YES,
        (__bridge NSString *)kCGImageSourceCreateThumbnailWithTransform:@YES,
        (__bridge NSString *)kCGImageSourceThumbnailMaxPixelSize:@(std::min(maxEdge,std::max(w,h))),
        (__bridge NSString *)kCGImageSourceShouldAllowFloat:@NO,
        (__bridge NSString *)kCGImageSourceShouldCacheImmediately:@YES
    };
    auto raster = owned(CGImageSourceCreateThumbnailAtIndex(source.get(),0,(__bridge CFDictionaryRef)settings));
    request.checkpoint();
    size_t width = CGImageGetWidth(raster.get()), height = CGImageGetHeight(raster.get());
    check(CGImageSourceGetStatusAtIndex(source.get(),0) == kCGImageStatusComplete &&
          width && height && width <= maxEdge && height <= maxEdge, "缩略图解码尺寸无效。");
    const size_t sourceStride = CGImageGetBytesPerRow(raster.get());
    if (!sourceStride || sourceStride > inputLimit/height) throw BudgetError("缩略图行距超过内存预算。");

    // An ImageIO image may still reference its encoded provider. Draw into an
    // independent allocation; only that bitmap may escape this worker scope.
    request.options.requireBytes(width*height*4);
    auto color = owned(CGColorSpaceCreateWithName(kCGColorSpaceSRGB));
    auto context = owned(CGBitmapContextCreate(nullptr,width,height,8,0,color.get(),
        uint32_t(kCGImageAlphaPremultipliedFirst) | uint32_t(kCGBitmapByteOrder32Little)));
    CGContextSetBlendMode(context.get(), kCGBlendModeCopy);
    CGContextDrawImage(context.get(),CGRectMake(0,0,width,height),raster.get());
    request.checkpoint();
    auto bitmap = owned(CGBitmapContextCreateImage(context.get()));
    const size_t stride = CGImageGetBytesPerRow(bitmap.get());
    if (stride < width*4 || stride > cacheLimit/height) throw BudgetError("缩略图超过缓存上限。");
    size_t cost = stride * height;
    request.options.requireBytes(cost);
    // Preserve original display dimensions for the compact inspector.
    unsigned orientation = [fields[(__bridge NSString *)kCGImagePropertyOrientation] unsignedIntValue];
    NSSize display = orientation >= 5 && orientation <= 8 ? NSMakeSize(h,w) : NSMakeSize(w,h);
    NSImage *thumbnail = [[NSImage alloc] initWithCGImage:bitmap.get() size:display];
    check(thumbnail != nil, "无法创建缩略图。");
    thumbnail.cacheMode = NSImageCacheNever;
    return {version,thumbnail,cost};
}
} // namespace

@implementation MCSourceCache {
    dispatch_semaphore_t _worker;
    std::mutex _lock;
    std::atomic<uint64_t> _generation;
    std::list<Entry> _items;
    NSUInteger _total;
    size_t _limit;
    Clock::time_point _deadline;
    dispatch_source_t _timer, _pressure;
}

- (instancetype)init {
    if ((self = [super init])) {
        _generation = 0;_limit=cacheLimit;
        _worker = dispatch_semaphore_create(1);
        auto queue = dispatch_get_global_queue(QOS_CLASS_UTILITY,0);
        __weak MCSourceCache *weak = self;
        _timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER,0,0,queue);
        dispatch_source_set_event_handler(_timer, ^{ [weak expire]; });
        dispatch_activate(_timer);
        _pressure = dispatch_source_create(DISPATCH_SOURCE_TYPE_MEMORYPRESSURE,0,
            DISPATCH_MEMORYPRESSURE_WARN | DISPATCH_MEMORYPRESSURE_CRITICAL,queue);
        dispatch_source_set_event_handler(_pressure, ^{ [weak clear]; });
        dispatch_activate(_pressure);
    }
    return self;
}

- (void)dealloc {
    dispatch_source_cancel(_timer);
    dispatch_source_cancel(_pressure);
}

- (NSUInteger)totalBytes {
    std::lock_guard guard(_lock);
    return _total;
}

- (void)clearLocked {
    ++_generation;
    _items.clear();
    _total = 0;
    dispatch_source_set_timer(_timer,DISPATCH_TIME_FOREVER,DISPATCH_TIME_FOREVER,0);
}

- (void)setPreviewBudget:(size_t)bytes {
    std::lock_guard guard(_lock);
    _limit=std::min(cacheLimit,bytes/8);
    [self clearLocked];
}
- (void)clear {
    std::lock_guard guard(_lock);
    [self clearLocked];
}

- (void)armTimerLocked {
    auto delay = std::chrono::duration_cast<std::chrono::nanoseconds>(_deadline - Clock::now()).count();
    dispatch_source_set_timer(_timer,dispatch_time(DISPATCH_TIME_NOW,std::max<int64_t>(0,delay)),
                              DISPATCH_TIME_FOREVER,100*NSEC_PER_MSEC);
}

- (void)expire {
    std::lock_guard guard(_lock);
    if (_items.empty()) return;
    // An already queued timer event may arrive after a new hit.
    if (Clock::now() < _deadline) [self armTimerLocked];
    else [self clearLocked];
}

- (NSImage *)thumbnailForURL:(NSURL *)url options:(const mica::gsc::ReadOptions&)options {
    using namespace mica::gsc;
    Request request{options,_generation,_generation.load()};
    try {
        @try {
            DecodeSlot slot(_worker,request);
            request.checkpoint();
            Source input(url);
            auto version = input.info();
            if (version.st_size > off_t(inputLimit)) throw BudgetError("源图片超过 192 MiB。");
            options.requireBytes(version.st_size);
            request.checkpoint();
            {
                std::lock_guard guard(_lock);
                if (_generation != request.ticket) throw Cancelled();
                for (auto it = _items.begin(); it != _items.end(); ++it) {
                    if (!sameFile(it->version,version)) continue;
                    if (!sameVersion(it->version,version)) {
                        _total -= it->bytes;
                        _items.erase(it);
                        break;
                    }
                    options.requireBytes(it->bytes);
                    _items.splice(_items.begin(),_items,it);
                    _deadline = Clock::now()+idle;
                    [self armTimerLocked];
                    return _items.front().thumbnail;
                }
            }
            Entry item = decode(input.fd,version,request);
            struct stat current{};
            check(sameVersion(input.info(),version) && lstat(url.fileSystemRepresentation,&current)==0 &&
                  sameVersion(current,version), "源图片已更改，请重新打开。");
            request.checkpoint();
            std::lock_guard guard(_lock);
            if (_generation != request.ticket) throw Cancelled();
            // Also cap object overhead for thousands of tiny images.
            if(item.bytes>_limit)return item.thumbnail;
            while (_items.size() >= 128 || _total > _limit-item.bytes) {
                _total -= _items.back().bytes;
                _items.pop_back();
            }
            _items.push_front(item);
            _total += item.bytes;
            _deadline = Clock::now()+idle;
            [self armTimerLocked];
            return item.thumbnail;
        } @catch (NSException *) {
            throw Error("系统无法读取图片缩略图。");
        }
    } catch (const std::bad_alloc&) {
        throw BudgetError("没有足够的内存来创建缩略图。");
    }
}
@end
