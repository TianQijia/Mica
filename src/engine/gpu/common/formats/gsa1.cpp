// GSA1: ordered independent device batches and a bounded UTF-8 file index.
// CPU and device codecs share the same file index and selection plan.
#include "gsa1.hpp"
#include "gsc1.hpp"
#include "gpb1.hpp"
#include "gsc_source.hpp"
#include "gsc_common_source.hpp"
#include "gsc_tiff_source.hpp"
#include "gsa_cpu_block.hpp"
#include "bmp_layout.hpp"
#include "../../../archive/container/archive_hash.hpp"
#include "../../../common/file_io.hpp"
#ifdef _WIN32
#include "../../../platform/windows/gsa_paths.hpp"
#elif defined(__linux__)
#include "../../../platform/linux/gsa_paths.hpp"
#else
#include "../../../platform/macos/gsa_paths.hpp"
#endif
#include "../../../archive/container/validation.hpp"
#include "../runtime/batch_workers.hpp"
#include "../runtime/mixed_prepared.hpp"
#include "../../../common/image_limits.hpp"
#include "../../../common/weighted_progress.hpp"
#include "viewer_progress.hpp"
#include "verification.hpp"
#include <fstream>
#include <future>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string_view>
#include <type_traits>
#include "../../../archive/container/jobs.hpp"

namespace mica::gsc::gsa1 {
namespace {
namespace fs = std::filesystem;
using std::string;
using std::vector;
using shp::Hash;
using shfile::Output;
using shfile::Stage;
static_assert(sizeof(std::streamoff) >= 8, "GSA1 requires 64-bit file offsets");
constexpr Wide maxFile = std::numeric_limits<std::streamoff>::max();
constexpr U maxFiles = 250000, maxIndex = 96u << 20, maxBatch = 32u << 20;
constexpr U maxRows = 96u << 20, maxPng = 512, recordBytes = 44;
constexpr U maxBmpBatch = 96u << 20; // independent whole-file BMP original-byte bound
constexpr char magic[] = "GSA1\r\n\x1a\n", trailer[] = "GSAEND1\n";
constexpr U footer = 8 + 32 + 8;
static_assert(sizeof(magic) == 9 && sizeof(trailer) == 9);
constexpr U ordinary = 0, pictures = 1, bitmap = 2, jpegRecipe = 3,tiffRecipe=4;
constexpr U cpuZstd=cpu_block::zstd,cpuStore=cpu_block::store;

void put(Bytes& b, U value) {
    for (int j = 0; j < 4; ++j) b.push_back(Byte(value >> (8 * j)));
}
void put64(Bytes& b, Wide value) {
    put(b, U(value));
    put(b, U(value >> 32));
}
template<class T> void append(Bytes& b, const T& data) {
    b.insert(b.end(), data.begin(), data.end());
}
struct Reader {
    const Bytes& data;
    size_t pos = 0;
    const Byte* take(size_t n) {
        check(n <= data.size() - pos, "Truncated GSA1 index");
        auto p = data.data() + pos;
        pos += n;
        return p;
    }
    U word() {
        const Byte* p = take(4);
        return U(p[0]) | (U(p[1]) << 8) | (U(p[2]) << 16) | (U(p[3]) << 24);
    }
    Wide wide() {
        Wide lo = word();
        return lo | (Wide(word()) << 32);
    }
    Hash digest() {
        Hash h;
        std::memcpy(h.data(), take(h.size()), h.size());
        return h;
    }
};
// Bypass unbuffered filebuf: some libc++ builds turn a bulk read into
// one refill per byte. A positional read also avoids sharing a seek cursor
// between the reader and the CPU workers. Never prefetch unselected data.
class ArchiveInput {
    using Handle=shfile::native::Handle;
#ifdef _WIN32
    Handle handle=INVALID_HANDLE_VALUE;
#else
    Handle handle=-1;
#endif
public:
    ArchiveInput()=default;
    ArchiveInput(const ArchiveInput&)=delete;
    ArchiveInput& operator=(const ArchiveInput&)=delete;
    ~ArchiveInput() { close(); }
    void close() noexcept {
#ifdef _WIN32
        if (handle!=INVALID_HANDLE_VALUE) CloseHandle(std::exchange(handle,INVALID_HANDLE_VALUE));
#else
        if (handle>=0) ::close(std::exchange(handle,-1));
#endif
    }
    Wide open(const fs::path& path) {
        const auto name=shfile::inputPath(path);
#ifdef _WIN32
        handle=CreateFileW(name.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,
                           nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        LARGE_INTEGER length{};
        check(handle!=INVALID_HANDLE_VALUE && GetFileType(handle)==FILE_TYPE_DISK &&
              GetFileSizeEx(handle,&length) && length.QuadPart>=0,"Cannot open GSA1 archive");
        return Wide(length.QuadPart);
#else
        static_assert(sizeof(off_t)>=8,"GSA1 requires large file support");
        handle=::open(name.c_str(),O_RDONLY|O_CLOEXEC);
        struct stat info{};
        check(handle>=0 && !::fstat(handle,&info) && S_ISREG(info.st_mode) && info.st_size>=0,
              "Cannot open GSA1 archive");
        return Wide(info.st_size);
#endif
    }
    Bytes read(Wide position,U count) const {
        check(position<=maxFile-count,"Invalid GSA1 read range");
        Bytes bytes(count);
        for (size_t at=0;at<count;) {
            const U request=std::min<U>(count-U(at),4u<<20);
#ifdef _WIN32
            // A synchronous file handle with an explicit 64-bit offset.
            OVERLAPPED location{};
            location.Offset=DWORD(position+at);
            location.OffsetHigh=DWORD((position+at)>>32);
            DWORD n=0;
            check(ReadFile(handle,bytes.data()+at,request,&n,&location) && n,"Truncated GSA1 data");
#else
            const auto n=::pread(handle,bytes.data()+at,request,off_t(position+at));
            if (n<0 && errno==EINTR) continue;
            check(n>0,"Truncated GSA1 data");
#endif
            at+=size_t(n);
        }
        return bytes;
    }
};

struct Entry {
    string name;
    fs::path source;
    fs::file_time_type modified{};
    Hash hash{};
    Wide at = 0, size = 0, stored = 0;
    U mode = 0, pngRows = 0,bmpRows=0;
    bool directory = false, png = false, originalPng = false, bmp = false, originalBmp = false, jpeg = false,tiff=false, storeOnly=false, cpuCompressed=false, cpuStored=false, legacyBytes=false;
};
struct Batch {
    U kind = ordinary, raw = 0, stored = 0;
    Hash hash{};
    Wide at = 0, wire = 0;
};
struct Piece {
    size_t id;
    Wide offset; // relative to the original file
    U pos, size; // relative to the uncompressed batch
    bool verified=false; // only after an independent whole-member comparison
};

struct Catalog {
    Hash indexSha256{};
    vector<Entry> entries;
    vector<Batch> batches;
    Wide original = 0, packed = 0;
    size_t indexSize = 8;

    void layout(const ReadOptions& options) {
        std::map<shfile::native::PathKey, size_t, shfile::native::LessPath> names;
        const auto empty = shp::sha(nullptr, 0);
        original = 0;
        indexSize = 8;
        for (size_t i = 0; i < entries.size(); ++i) {
            options.checkpoint();
            auto& e = entries[i];
            shp::checkPath(e.name);
            const auto path = fs::u8path(e.name);
            for (const auto& part : path) shfile::native::checkComponent(part);
            const auto slash = e.name.rfind('/');
            if (slash != string::npos) {
                const auto parent = e.name.substr(0, slash);
                auto it = names.find(shfile::native::pathKey(fs::u8path(parent)));
                check(it != names.end() && entries[it->second].directory &&
                      entries[it->second].name == parent, "Missing GSA1 parent directory");
            }
            if (!names.emplace(shfile::native::pathKey(path), i).second)
                throw Error("Duplicate GSA1 path: " + e.name);
            check(e.mode <= 0777 && e.size <= maxFile - original, "Invalid GSA1 mode or size");
            if (e.directory) check(!e.size && e.hash == Hash{}, "Invalid GSA1 directory");
            else if (!e.size) check(e.hash == empty, "Invalid GSA1 empty-file digest");
            e.at = original;
            original += e.size;
            indexSize += 52 + e.name.size();
            check(indexSize <= maxIndex, "GSA1 index exceeds 96 MiB");
        }
    }

    vector<Piece> pieces(const Batch& b) const {
        vector<Piece> result;
        const Wide end = b.at + b.raw;
        auto it = std::upper_bound(entries.begin(), entries.end(), b.at,
            [](Wide first, const Entry& e) { return first < e.at + e.size; });
        for (; it != entries.end() && it->at < end; ++it) {
            if (!it->size) continue;
            const Wide start = std::max(it->at, b.at);
            const Wide limit = std::min(end, it->at + it->size);
            result.push_back({size_t(it - entries.begin()), start - it->at,
                              U(start - b.at), U(limit - start)});
        }
        return result;
    }

    Bytes serialize() const {
        Bytes index;
        index.reserve(indexSize + recordBytes * batches.size());
        put(index, U(batches.size()));
        for (const Batch& b : batches) {
            put(index, b.kind); put(index, b.raw); put(index, b.stored); append(index, b.hash);
        }
        put(index, U(entries.size()));
        for (const Entry& e : entries) {
            put(index, U(e.name.size())); append(index, e.name);
            put(index, e.directory ? 0 : 1); put(index, e.mode);
            put64(index, e.size); append(index, e.hash);
        }
        check(index.size() <= maxIndex, "GSA1 index exceeds 96 MiB");
        return index;
    }

    void parse(const Bytes& index, Wide indexStart, const ReadOptions& options) {
        Reader r{index};
        const U count = r.word();
        check(count <= (index.size() - 8) / recordBytes, "Invalid GSA1 batch count");
        Wide wire = 8, logical = 0;
        for (U i = 0; i < count; ++i) {
            options.checkpoint();
            Batch b;
            b.kind = r.word(); b.raw = r.word(); b.stored = r.word(); b.hash = r.digest();
            b.at = logical; b.wire = wire;
            check(b.raw && (b.kind<=tiffRecipe||b.kind==cpuZstd||b.kind==cpuStore) && b.raw <= (b.kind==bitmap?maxBmpBatch:maxBatch) &&
                  b.stored && b.stored <= indexStart - wire, "Invalid GSA1 batch");
            const U blocks = (b.raw + 16383) / 16384;
            if (b.kind == ordinary)
                check(b.stored >= 52 + 6 * blocks && b.stored <= 52 + b.raw + 5 * blocks,
                      "Invalid GSA1 byte batch size");
            else if(b.kind==pictures||b.kind==jpegRecipe||b.kind==tiffRecipe){
                check(b.stored < b.raw,"Invalid GSA1 image batch size");
                if(b.kind==jpegRecipe)check(b.stored>=source::headerBytes+25,"Invalid GSA1 JPEG source size");
                if(b.kind==tiffRecipe)check(b.stored>=source::headerBytes+12+8+52,"Invalid GSA1 TIFF source size");
            }
            else if(b.kind==bitmap)check(b.stored>=source::headerBytes+8&&
                       (b.stored<b.raw||(b.raw>maxBatch&&b.stored==b.raw+source::headerBytes)),
                       "Invalid GSA1 BMP batch size");
            else if(b.kind==cpuZstd)check(b.stored<b.raw,"Invalid GSA1 CPU Zstd block size");
            else check(b.stored==b.raw,"Invalid GSA1 CPU stored block size");
            wire += b.stored;
            logical += b.raw;
            batches.push_back(b);
        }
        check(wire == indexStart, "GSA1 data does not exactly cover the payload");
        const U files = r.word();
        check(files <= maxFiles && files <= (index.size() - r.pos) / 53, "Invalid GSA1 file count");
        for (U i = 0; i < files; ++i) {
            options.checkpoint();
            Entry e;
            const U n = r.word();
            check(n && n <= 4095, "Invalid GSA1 path length");
            e.name.assign(reinterpret_cast<const char*>(r.take(n)), n);
            const U type = r.word();
            check(type <= 1, "Unknown GSA1 entry");
            e.directory = type == 0;
            e.mode = r.word(); e.size = r.wide(); e.hash = r.digest();
            entries.push_back(std::move(e));
        }
        check(r.pos == index.size(), "Trailing GSA1 index data");
        layout(options);
        check(logical == original, "GSA1 data does not match file sizes");
        for (const Batch& b : batches) {
            options.checkpoint();
            const auto ranges = pieces(b);
            if (b.kind == pictures)
                check(!ranges.empty() && ranges.size() <= maxPng, "Invalid GSA1 PNG batch count");
            if(b.kind==bitmap||b.kind==jpegRecipe||b.kind==tiffRecipe)check(ranges.size()==1,"Invalid GSA1 source batch count");
            for (const auto& p : ranges) {
                Entry& e = entries[p.id];
                if (b.kind == pictures) {
                    check(!p.offset && p.size == e.size, "Split file in GSA1 PNG batch");
                    e.png = true;
                } else if(b.kind==bitmap){
                    check(!p.offset && p.size==e.size,"Split file in GSA1 BMP batch");e.bmp=true;
                    e.originalBmp=b.stored==b.raw+source::headerBytes;
                } else if(b.kind==jpegRecipe){
                    check(!p.offset&&p.size==e.size,"Split file in GSA1 JPEG batch");e.jpeg=true;
                } else if(b.kind==tiffRecipe){
                    check(!p.offset&&p.size==e.size,"Split file in GSA1 TIFF batch");e.tiff=true;
                } else if(b.kind==cpuZstd)e.cpuCompressed=true;
                else if(b.kind==cpuStore)e.cpuStored=true;
                else if(b.kind==ordinary)e.legacyBytes=true;
                // A shared compressed batch has no per-file boundary. Assign
                // proportional shares without losing bytes to rounding.
                e.stored += Wide(p.pos + p.size) * b.stored / b.raw - Wide(p.pos) * b.stored / b.raw;
            }
        }
    }
};

string lowerAscii(string v) {
    for (char& c : v) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return v;
}

// An IHDR is only an admission estimate. The PNG codec must check the
// complete stream and its own decoded-row limits before using the recipe.
U rowBudget(const Entry& e) {
    if (e.size < 33 || e.size > maxBatch || lowerAscii(e.source.extension().u8string()) != ".png")
        return 0;
    Byte h[29];
    std::ifstream file(e.source, std::ios::binary);
    if (!file.read(reinterpret_cast<char*>(h), sizeof(h)) ||
        std::memcmp(h, "\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16) || h[26] || h[27] || h[28])
        return 0;
    auto big = [](const Byte* p) {
        return (U(p[0]) << 24) | (U(p[1]) << 16) | (U(p[2]) << 8) | p[3];
    };
    const U w = big(h + 16), height = big(h + 20), bits = h[24], color = h[25];
    if (!w || !height || w > 32768 || height > 32768 ||
        (bits != 1 && bits != 2 && bits != 4 && bits != 8 && bits != 16)) return 0;
    const U channels = color == 0 || color == 3 ? 1 : color == 2 ? 3 :
                       color == 4 ? 2 : color == 6 ? 4 : 0;
    if (!channels) return 0;
    const Wide bytes = ((Wide(w) * channels * bits + 7) / 8 + 1) * height;
    return bytes <= maxRows ? U(bytes) : 0;
}

// Admission based on the fixed BMP header; the encoder reparses the
// complete bytes after reading, so a changed or unsupported source is ordinary.
U bmpBudget(const Entry& e) {
    if(e.size<54||e.size>maxBmpBatch||lowerAscii(e.source.extension().u8string())!=".bmp")return 0;
    Byte h[54];
    std::ifstream file(e.source,std::ios::binary);
    if(!file.read(reinterpret_cast<char*>(h),sizeof(h)))return 0;
    try{return bmp::Layout::readHeader(h,sizeof(h),size_t(e.size)).raster;}
    catch(const Error&){return 0;}
}

bool jpegCandidate(const Entry& e){
    if(e.size<128||!image_source::matchesExtension(image_source::jpeg,lowerAscii(e.source.extension().u8string())))return false;
    Byte h[3];std::ifstream input(e.source,std::ios::binary);
    return bool(input.read(reinterpret_cast<char*>(h),sizeof(h)))&&image_source::detect(h,sizeof(h))==image_source::jpeg;
}

struct TiffHint{bool eligible=false,compressed=false;};
TiffHint tiffHint(const Entry& e){
    if(e.size<8||!image_source::matchesExtension(image_source::tiff,lowerAscii(e.source.extension().u8string())))return {};
    std::ifstream file(e.source,std::ios::binary);
    Byte h[8];if(!file.read(reinterpret_cast<char*>(h),sizeof(h))||!tiff::signature(h,sizeof(h)))return {};
    const bool big=h[0]=='M';
    auto u16=[&](const Byte* p){return big?U(p[0])<<8|p[1]:U(p[1])<<8|p[0];};
    auto u32=[&](const Byte* p){return big?u16(p)<<16|u16(p+2):u16(p+2)<<16|u16(p);};
    const U at=u32(h+4);
    if(at<8||at%2||Wide(at)+2>e.size)return {};
    file.seekg(at);
    Byte n[2];if(!file.read(reinterpret_cast<char*>(n),2))return {};
    const U tags=u16(n);
    if(!tags||tags>tiff::maxTags||Wide(at)+6+12ull*tags>e.size)return {};
    Bytes table(12*size_t(tags)+4);
    if(!file.read(reinterpret_cast<char*>(table.data()),table.size()))return {};
    bool compression=false,tiled=false,planar=false,multi=u32(table.data()+12*tags)!=0;
    for(U i=0;i<tags;++i){
        const Byte* tag=table.data()+12*i;const U id=u16(tag),type=u16(tag+2),count=u32(tag+4);
        if(id>=322&&id<=325)tiled=true;
        if((id==259||id==284)&&count==1&&(type==3||type==4)){
            const U value=type==3?u16(tag+8):u32(tag+8);
            if(id==259&&value!=1)compression=true;
            if(id==284&&value!=1)planar=true;
        }
    }
    return {!compression&&!tiled&&!planar&&!multi&&e.size>=128&&e.size<=maxBatch,compression};
}

bool storeCandidate(const Entry& e){
    if(e.directory||!e.size)return false;
    Byte head[256]{};std::ifstream input(e.source,std::ios::binary);
    input.read(reinterpret_cast<char*>(head),sizeof(head));
    return cpu_block::compressedSource(head,size_t(input.gcount()));
}

// Only probe PNGs displaced by the encoder budget. A stored DEFLATE stream
// can still be very compressible as bytes. The normal CPU block writer
// validates the actual saving and retains its STORE fallback.
bool compressiblePrefix(const Entry& e) {
    constexpr size_t sample = 64u << 10;
    if (e.size < sample) return false;
    std::ifstream input(e.source, std::ios::binary);
    Bytes bytes(sample);
    if (!input.read(reinterpret_cast<char*>(bytes.data()), sample)) return false;
    Bytes output(ZSTD_compressBound(sample));
    const size_t n = ZSTD_compress(output.data(),output.size(),bytes.data(),bytes.size(),1);
    return !ZSTD_isError(n) && n <= sample*3/4;
}

// Only new archives use these working-set limits. Older archives retain the
// full wire limits. Reserve room for the PNG block index, token decisions,
// predictor workspace and raster frame processing alongside the upload.
struct BatchLimits {
    U bytes, rows, bmpBytes;
    explicit BatchLimits(size_t budget) {
        constexpr size_t mib = 1u << 20;
        const size_t units = budget / mib;
        bytes = U(std::min<size_t>(maxBatch, std::max<size_t>(1, units / 64) * mib));
        rows = U(std::min<size_t>(maxRows, (units > 128 ? (units - 128) / 24 : 0) * mib));
        bmpBytes=U(std::min<size_t>(maxBmpBatch,std::max<size_t>(1,units/12)*mib));
    }
};
void scan(Catalog& c, const vector<string>& sources, unsigned jobs, std::unique_ptr<Codec>& device,bool fast,bool cpuJpeg,Backend backend,const ReadOptions& options) {
    struct Node { fs::path path; string name; };
    vector<Node> pending;
    for (const auto& arg : sources) {
        options.checkpoint();
        auto absolute = shfile::absolutePath(fs::u8path(arg));
        // A trailing separator leaves an empty filename on POSIX and can
        // cause symlink_status to follow a directory link. Normalize it before
        // deriving the archive root name or checking the source type.
        if (absolute.filename().empty() && absolute != absolute.root_path())
            absolute = absolute.parent_path();
        check(absolute != absolute.root_path(), "Choose a file or folder below the volume root");
        auto path = shfile::inputPath(absolute);
        const bool omit = sources.size() == 1 && fs::is_directory(fs::symlink_status(path));
        pending.push_back({path, omit ? "" : path.filename().u8string()});
    }
    const auto empty = shp::sha(nullptr, 0);
    size_t index = 8;
    while (!pending.empty()) {
        options.checkpoint();
        Node node = std::move(pending.back());
        pending.pop_back();
        const auto status = fs::symlink_status(node.path);
        check(!fs::is_symlink(status), "GSA1 does not follow symbolic links");
        const bool directory = fs::is_directory(status);
        if (!directory && lowerAscii(node.path.filename().u8string()) == ".ds_store") continue;
        const U mode = shfile::sourceMode(node.path, status);
        check(directory || fs::is_regular_file(status), "Expected a regular file or directory");
        if (!node.name.empty()) {
            shp::checkPath(node.name);
            index += 52 + node.name.size();
            check(c.entries.size() < maxFiles && index <= maxIndex, "GSA1 file or index limit exceeded");
            Entry e;
            e.name = node.name; e.source = node.path; e.mode = mode; e.directory = directory;
            if (!directory) {
                e.size = fs::file_size(node.path);e.modified=fs::last_write_time(node.path);
                if (!e.size) e.hash = empty;
            }
            c.entries.push_back(std::move(e));
        }
        if (directory) {
            const string base = node.name.empty() ? "" : node.name + "/";
            for (const auto& item : fs::directory_iterator(node.path)) {
                options.checkpoint();
                check(pending.size() < maxFiles, "GSA1 file count limit exceeded");
                pending.push_back({item.path(), base + item.path().filename().u8string()});
            }
        }
    }
    const U cpuBytes=U(std::min<size_t>(maxBatch,std::max<size_t>(1u<<20,mixed::budget(shlimit::budgetBytes())/4)));
    parallel(c.entries.size(),jobs,[&](size_t i){
        auto& e=c.entries[i];
        options.checkpoint();
        e.pngRows=rowBudget(e);e.bmpRows=bmpBudget(e);e.storeOnly=storeCandidate(e);
        const auto hint=tiffHint(e);e.tiff=hint.eligible;e.storeOnly=e.storeOnly||hint.compressed;
        e.jpeg=cpuJpeg&&!fast&&e.size<=cpuBytes&&jpegCandidate(e);
    });
    if(std::any_of(c.entries.begin(),c.entries.end(),[](const Entry& e){return e.pngRows||e.bmpRows;}))
        device=std::make_unique<Codec>(backend,workBudget(jobs,backend).inner);
    const BatchLimits limits(device?device->limit():0);
    for(auto& e:c.entries){
        const U rows=e.pngRows;
        e.pngRows=e.size<=limits.bytes&&rows<=limits.rows?rows:0;
        if (!fast && rows && !e.pngRows && e.storeOnly) {
            options.checkpoint();
            if (compressiblePrefix(e)) e.storeOnly=false;
        }
        if(fast && (!device || !device->onCpu()) && PngBatches::fastByteBatch(e.size,rows))e.pngRows=0;
        const bool fitsBmp=e.size<=limits.bytes||(e.size>maxBatch&&e.size<=limits.bmpBytes);
        e.bmp=fitsBmp&&e.bmpRows!=0;
        // TIFF is an independent whole-file image record, not an ordinary
        // frame or PNG replay group. Keep its 32 MiB wire cap, but admit the
        // previously excluded 18 MiB corpus file under a 1 GiB budget.
        e.tiff=e.tiff&&e.size<=(device?std::min<U>(maxBatch,limits.bmpBytes):maxBatch);
    }
    std::sort(c.entries.begin(), c.entries.end(), [](const Entry& a, const Entry& b) {
        if (a.directory != b.directory) return a.directory;
        if(a.bmp!=b.bmp)return !a.bmp;
        if(a.tiff!=b.tiff)return !a.tiff;
        if(a.jpeg!=b.jpeg)return !a.jpeg;
        if (bool(a.pngRows) != bool(b.pngRows)) return !a.pngRows;
        if(!a.bmp&&!a.tiff&&!a.jpeg&&!a.pngRows&&a.storeOnly!=b.storeOnly)return !a.storeOnly;
        return a.name < b.name;
    });
    // Ordinary files retain the same shared batches. Interleave independent
    // CPU JPEGs between natural GPU image batches instead of clustering all
    // CPU work at one end of the archive. Paths and wire layout are derived
    // from the resulting order, so the reader needs no new format.
    if(std::any_of(c.entries.begin(),c.entries.end(),[](const Entry& e){return e.jpeg;})&&
       std::any_of(c.entries.begin(),c.entries.end(),[](const Entry& e){return e.pngRows||e.bmp||e.tiff;})){
        vector<Entry> regular,images,jpegs;
        for(auto& e:c.entries){
            if(e.jpeg)jpegs.push_back(std::move(e));
            else if(e.bmp||e.tiff||e.pngRows)images.push_back(std::move(e));
            else regular.push_back(std::move(e));
        }
        size_t cpu=0,gpu=0;
        while(cpu<jpegs.size()||gpu<images.size()){
            if(cpu<jpegs.size())regular.push_back(std::move(jpegs[cpu++]));
            if(gpu==images.size())continue;
            if(images[gpu].bmp||images[gpu].tiff){regular.push_back(std::move(images[gpu++]));continue;}
            U rows=0,bytes=0,count=0;
            while(gpu<images.size()&&!images[gpu].bmp&&!images[gpu].tiff&&count<maxPng&&
                  images[gpu].pngRows<=limits.rows-rows&&images[gpu].size<=limits.bytes-bytes){
                rows+=images[gpu].pngRows;bytes+=U(images[gpu].size);++count;
                regular.push_back(std::move(images[gpu++]));
            }
            check(count!=0,"Invalid mixed GSA1 PNG admission");
        }
        c.entries=std::move(regular);
    }
    c.layout(options);
    U pngCount = 0, pngRows = 0;
    Wide cursor = 0;
    auto newBatch = [&](U kind) {
        check(c.batches.size() < (maxIndex - c.indexSize) / recordBytes, "Too many GSA1 batches");
        c.batches.emplace_back();
        c.batches.back().at = cursor;
        c.batches.back().kind = kind;
        pngCount = pngRows = 0;
    };
    for (const Entry& e : c.entries) {
        if (!e.size) continue;
        if(e.bmp||e.jpeg||e.tiff){
            newBatch(e.bmp?bitmap:e.tiff?tiffRecipe:jpegRecipe);c.batches.back().raw=U(e.size);cursor+=e.size;continue;
        }
        if (e.pngRows) {
            if (c.batches.empty() || c.batches.back().kind != pictures || pngCount == maxPng ||
                e.pngRows > limits.rows - pngRows || e.size > limits.bytes - c.batches.back().raw)
                newBatch(pictures);
            ++pngCount;
            pngRows += e.pngRows;
            c.batches.back().raw += U(e.size);
            cursor += e.size;
            continue;
        }
        const U kind=e.storeOnly?cpuStore:cpuZstd;
        for (Wide left = e.size; left;) {
            if (c.batches.empty() || c.batches.back().raw == cpuBytes ||
                c.batches.back().kind != kind) newBatch(kind);
            Batch& b = c.batches.back();
            const U take = U(std::min<Wide>(cpuBytes-b.raw,left));
            b.raw += take;
            cursor += take;
            left -= take;
        }
    }
    check(cursor == c.original, "GSA1 batch coverage mismatch");
}

// Each parent precedes its children in a validated catalog. Propagate
// selection down once and required disk directories back up once.
struct Plan {
    vector<bool> selected, required;
    vector<size_t> work;
    Plan(const Catalog& c, const Selection& names, const ReadOptions& options, bool single)
        : selected(c.entries.size(), names.empty()) {
        check(!options.expectedIndex || *options.expectedIndex==c.indexSha256,
              "GSA1 archive changed since listing");
        check(!options.requireSelection || !names.empty(),"Empty GSA1 selection");
        if (!names.empty()) {
            std::map<std::string_view,size_t> ids;
            for (size_t i=0; i<c.entries.size(); ++i) {
                options.checkpoint();
                ids.emplace(c.entries[i].name,i);
            }
            for (string name : names) {
                options.checkpoint();
                std::replace(name.begin(),name.end(),'\\','/');
                const auto end=name.find_last_not_of('/');
                check(end!=string::npos,"Invalid GSA1 selector");
                name.resize(end+1);
                shp::checkPath(name);
                auto it=ids.find(name);
                if (it==ids.end()) throw Error("GSA1 entry not found: "+name);
                check(!single || !c.entries[it->second].directory,"Expected one GSA1 file");
                selected[it->second]=true;
            }
            vector<size_t> parent(c.entries.size(),string::npos);
            for (size_t i=0; i<c.entries.size(); ++i) {
                options.checkpoint();
                const std::string_view name=c.entries[i].name;
                const auto slash=name.rfind('/');
                if (slash==string::npos) continue;
                parent[i]=ids.at(name.substr(0,slash));
                if (selected[parent[i]]) selected[i]=true;
            }
            required=selected;
            for (size_t i=parent.size(); i-- > 0;)
                if (required[i] && parent[i]!=string::npos) required[parent[i]]=true;
        } else required=selected;
        for (size_t i=0; i<c.batches.size(); ++i) {
            options.checkpoint();
            if (!names.empty()) {
                const auto parts=c.pieces(c.batches[i]);
                if (std::none_of(parts.begin(),parts.end(),[&](Piece p){return selected[p.id];})) continue;
            }
            work.push_back(i);
        }
    }
};

// Each operation owns its weighted file counters. The same ordered batch
// completion callback remains available to clients measuring shared work.
struct Operation {
    const ReadOptions& options;
    size_t completed = 0, total = 0;
    Phase current = Phase::scanning;
    shp::WeightedProgress files;
    std::mutex gate;

    Operation(const ReadOptions& request) : options(request) {}
    void start(Phase next, const Catalog& c, const Plan* plan=nullptr) {
        current=next;
        if (!options.onProgress) return;
        files.reset(c.entries.size(),98);
        for (size_t i=0; i<c.entries.size(); ++i) {
            const Entry& e=c.entries[i];
            if (!e.directory && (!plan || plan->selected[i])) files.include(i,double(e.size));
        }
        options.report(next,0,files.count);
    }
    void step(size_t id, const string& name, const char* label, double fraction) {
        if (!options.onProgress) return;
        std::lock_guard<std::mutex> lock(gate);
        const int percent=files.advance(id,fraction);
        if (percent>=0) options.report(current,files.done,files.count,unsigned(percent),label,name);
    }
    void advance() {
        ++completed;
        if (options.progress) options.progress(completed,total);
        options.checkpoint();
    }
};

struct Input {
    std::ifstream file;
    Wide consumed = 0;
    shp::SHA digest;
    explicit Input(const Entry& e) : file(shfile::inputPath(e.source), std::ios::binary) {
        if (!file) throw Error("Cannot open input: " + e.name);
    }
};

void writeArchive(Catalog& c,std::unique_ptr<Codec>& device,Output& output,unsigned jobs,bool fast,Backend backend,WorkBudget schedule,Operation& op){
    const unsigned codecJobs=schedule.inner;
    std::unique_ptr<PngBatches> scratch;
    auto gpuScratch=[&]() -> PngBatches& {
        check(bool(device),"GSA1 image recipe not admitted");
        if(!scratch)scratch=std::make_unique<PngBatches>(*device,fast);
        scratch->track(&op.options);
        return *scratch;
    };
    vector<std::unique_ptr<Input>> inputs(c.entries.size());
    auto read = [&](Piece p, Byte* dst) {
        op.options.checkpoint();
        auto& entry = c.entries[p.id];
        auto& state = inputs[p.id];
        if (!state) state = std::make_unique<Input>(entry);
        check(state->consumed == p.offset, "GSA1 input offset mismatch");
        if (p.size && !state->file.read(reinterpret_cast<char*>(dst), p.size))
            throw Error("Input changed or read failed: " + entry.name);
        state->digest.add(dst, p.size);
        state->consumed += p.size;
        if (state->consumed == entry.size) {
            if (state->file.peek() != std::char_traits<char>::eof() || state->file.bad())
                throw Error("Input changed during packing: " + entry.name);
            entry.hash = state->digest.end();
            state.reset();
        }
    };
    // Ordinary CPU blocks can be prepared concurrently even when a file
    // spans multiple blocks. Each worker reads its own explicit offset;
    // the ordered writer hashes exactly those source bytes in file order.
    auto readIndependent=[&](Piece p,Byte* dst){
        op.options.checkpoint();
        const auto& e=c.entries[p.id];
        check(fs::last_write_time(e.source)==e.modified,"Input changed before GSA1 CPU read");
        std::ifstream file(shfile::inputPath(e.source),std::ios::binary|std::ios::ate);
        check(file.tellg()==std::streamoff(e.size),"Input length changed before GSA1 CPU read");
        file.seekg(std::streamoff(p.offset));
        check(bool(file.read(reinterpret_cast<char*>(dst),p.size)),"Input changed during GSA1 CPU read");
        check(fs::file_size(e.source)==e.size&&fs::last_write_time(e.source)==e.modified,
              "Input changed during GSA1 CPU read");
    };
    output.write(reinterpret_cast<const Byte*>(magic), 8);
    parallel(c.entries.size(), jobs, [&](size_t i) {
        const auto& e = c.entries[i];
        if (!e.directory && !e.size) {
            read({i, 0, 0, 0}, nullptr);
            op.step(i, e.name, "空文件", 1);
        }
    });
    struct Ready {
        vector<Piece> parts;
        Bytes raw;
        vector<Bytes> images;
        std::optional<source::TiffPrepared> tiff;
    };
    auto prepare = [&](size_t index, unsigned workers) {
        op.options.checkpoint();
        const auto& b = c.batches[index];
        Ready packet;
        packet.parts = c.pieces(b);
        const auto& parts = packet.parts;
        if (b.kind == pictures) {
            packet.images.resize(parts.size());
            parallel(parts.size(), workers, [&](size_t i) {
                packet.images[i].resize(parts[i].size);
                read(parts[i], packet.images[i].data());
            });
        } else
        {
            packet.raw.resize(b.raw);
            parallel(parts.size(), workers, [&](size_t i) {
                if(b.kind==cpuZstd||b.kind==cpuStore)readIndependent(parts[i],packet.raw.data()+parts[i].pos);
                else read(parts[i], packet.raw.data() + parts[i].pos);
            });
        }
        if(b.kind==tiffRecipe){
            check(parts.size()==1&&packet.raw.size()==b.raw,"Incorrect GSA1 TIFF input");
            packet.tiff=source::prepareTiff(packet.raw,&c.entries[parts.front().id].hash);
        }
        return packet;
    };
    struct Encoded {Ready packet;Bytes bytes;bool unhashed=false,needsCpu=false;};
    struct OrderedHash {shp::SHA digest;Wide consumed=0;};
    vector<std::unique_ptr<OrderedHash>> hashes(c.entries.size());
    const size_t cap=mixed::budget(shlimit::budgetBytes());
    auto charge=[&](size_t index){
        const auto& batch=c.batches[index];
        const size_t raw=batch.raw;
        // STORE moves its only payload straight to the writer, even if a
        // file spans packets. Zstd can retain the original plus a working
        // copy and compressBound output. Keep image scratch conservative.
        const size_t weight=batch.kind==cpuStore ? raw+(1u<<20) :
            batch.kind==cpuZstd ? 3*raw+(2u<<20) : 4*raw+(1u<<20);
        return raw>maxBatch?std::max(weight,cap+1):weight;
    };
    auto cpuCompress=[&](size_t index,Encoded result){
        auto& b=c.batches[index];auto& raw=result.packet.raw;
        if(b.kind==jpegRecipe){
            result.bytes=source::tryJpegRecipe(raw,&c.entries[result.packet.parts.front().id].hash);
            if(!result.bytes.empty()){Bytes{}.swap(raw);return result;}
            b.kind=cpuStore; // JPEG is already compressed; don't trial Zstd.
        }else if(b.kind==bitmap&&b.raw>maxBatch){
            // Large BMP retains its existing exact BMP1 raw envelope,
            // since ordinary CPU records have the 32 MiB wire cap.
            result.bytes=source::storeBmpSource(raw,&c.entries[result.packet.parts.front().id].hash);
            Bytes{}.swap(raw);
            result.needsCpu=false;return result;
        }else if(b.kind==bitmap)b.kind=cpuZstd;
        else if(b.kind==tiffRecipe){
            b.kind=result.packet.tiff?cpuZstd:cpuStore;result.packet.tiff.reset();
        }
        else if(b.kind==pictures){
            // Unprofitable PNG reconstruction: store exact original files,
            // not a second compression attempt on their compressed IDAT.
            raw.reserve(b.raw);
            for(const auto& image:result.packet.images)append(raw,image);
            vector<Bytes>{}.swap(result.packet.images);b.kind=cpuStore;
        }
        check(raw.size()==b.raw&&(b.kind==cpuZstd||b.kind==cpuStore),"Invalid CPU GSA1 source block");
        // Only split members need original bytes retained for ordered SHA.
        if (result.unhashed) {
            const auto& parts=result.packet.parts;
            const auto complete=[&](const Piece& p) {
                return p.offset==0 && p.size==c.entries[p.id].size;
            };
            parallel(parts.size(),c.batches.size()==1?jobs:1,[&](size_t i) {
                const auto& p=parts[i];
                op.options.checkpoint();
                if (complete(p)) c.entries[p.id].hash=shp::sha(raw.data()+p.pos,p.size);
            });
            result.unhashed=!std::all_of(parts.begin(),parts.end(),complete);
        }
        const bool retain=result.unhashed && b.kind!=cpuStore;
        auto encoded=cpu_block::encode(retain?Bytes(raw):std::move(raw),b.kind==cpuStore,fast);
        b.kind=encoded.kind;result.bytes=std::move(encoded.payload);result.needsCpu=false;return result;
    };
    auto readPacket=[&](size_t index) {
        const unsigned workers=c.batches.size()==1?schedule.outer:1;
        auto packet=op.options.tracked(Backend::cpu,Phase::reading,c.batches[index].raw,
                                       [&] {return prepare(index,workers);});
        if (op.options.onProgress) for (const auto& p:packet.parts) {
            const auto& e=c.entries[p.id];
            // A split member must only advance through its ordered writer.
            if (!p.offset && p.size==e.size)
                op.step(p.id,e.name,"已读取",c.batches[index].kind==pictures?.25:.5);
        }
        return packet;
    };
    auto compress=[&](size_t index,Encoded packet){
        return op.options.tracked(Backend::cpu,Phase::encoding,c.batches[index].raw,[&] {
            return cpuCompress(index,std::move(packet));
        });
    };
    auto cpu=[&](size_t index){
        const auto kind=c.batches[index].kind;
        return compress(index,Encoded{readPacket(index),{},kind==cpuZstd||kind==cpuStore,false});
    };
    auto prepareGpu=[&](size_t index){return Encoded{readPacket(index),{},false,false};};
    auto gpu=[&](size_t index,std::optional<Encoded> prior){
        check(bool(prior),"GSA1 GPU packet not prepared");
        auto result=std::move(*prior);auto& b=c.batches[index];
        // A TIFF signature alone is not proof of an eligible GPU raster.
        // The CPU producer may reject its layout without opening any GPU.
        if(b.kind==tiffRecipe){
            if(!result.packet.tiff){result.needsCpu=true;return result;}
            if(!device)device=std::make_unique<Codec>(backend,codecJobs);
            if(b.raw>std::min<U>(maxBatch,BatchLimits(device->limit()).bmpBytes)){
                result.needsCpu=true;return result;
            }
        }
        auto& png=gpuScratch();auto& codec=*device;
        if(b.kind==bitmap){
            check(result.packet.parts.size()==1&&result.packet.raw.size()==b.raw,"Incorrect GSA1 BMP input");
            result.bytes=source::tryBmpRecipe(codec,png,result.packet.raw,fast,
                &c.entries[result.packet.parts.front().id].hash,op.options);
        }else if(b.kind==tiffRecipe){
            if(result.packet.tiff)result.bytes=op.options.tracked(codec.backend(),Phase::encoding,b.raw,[&] {
                return source::tryTiffRaster(codec,png,result.packet.raw,*result.packet.tiff,fast);
            });
        }else if(b.kind==pictures){
            PngBatches::Checkpoint step;
            if (op.options.onProgress) step=[&](size_t slot,PngBatches::Encoded stage,double fraction) {
                const auto id=result.packet.parts.at(slot).id;
                if (stage==PngBatches::Encoded::inflating) {
                    op.step(id,c.entries[id].name,"PNG 预解码",.25+.25*fraction);
                    return;
                }
                const bool frame=stage==PngBatches::Encoded::frame;
                op.step(id,c.entries[id].name,frame?"PNG 帧已编码":"PNG 像素已准备",frame?.75:.5);
            };
            if(!png.encode(result.packet.images,result.bytes,step))result.bytes.clear();
        }else throw Error("Ordinary GSA1 block dispatched to image codec");
        result.needsCpu=result.bytes.empty();
        if(!result.needsCpu){
            Bytes{}.swap(result.packet.raw);vector<Bytes>{}.swap(result.packet.images);
        }
        return result;
    };
    auto write=[&](size_t index,Encoded result){
        op.options.checkpoint();
        auto& b=c.batches[index];
        if(b.kind==tiffRecipe){
            check(bool(result.packet.tiff),"GSA1 TIFF CPU sink lost prepared recipe");
            result.bytes=source::finishTiffRecipe(*result.packet.tiff,result.bytes);
        }
        if(result.unhashed){
            const auto& source=b.kind==cpuStore?result.bytes:result.packet.raw;
            check(source.size()==b.raw,"Missing GSA1 split source bytes");
            for(const auto& p:result.packet.parts){
                if(!p.offset && p.size==c.entries[p.id].size)continue;
                auto& h=hashes[p.id];if(!h)h=std::make_unique<OrderedHash>();
                check(h->consumed==p.offset,"GSA1 CPU original hash offset mismatch");
                h->digest.add(source.data()+p.pos,p.size);h->consumed+=p.size;
                auto& e=c.entries[p.id];
                if(h->consumed==e.size){e.hash=h->digest.end();h.reset();}
            }
        }
        b.stored=U(result.bytes.size());
        op.options.tracked(Backend::cpu,Phase::writing,b.stored,[&] {
            b.hash=shp::sha(result.bytes);
            output.write(result.bytes);
        });
        for(const auto& p:result.packet.parts){
            const auto& e=c.entries[p.id];
            op.step(p.id,e.name,b.kind==jpegRecipe?"CPU JPEG 编码":
                b.kind==cpuZstd?"CPU Zstd":b.kind==cpuStore?"CPU STORE":
                b.kind==bitmap&&b.stored==b.raw+source::headerBytes?"CPU STORE BMP":"GSC1 图像编码",
                double(p.offset+p.size)/double(e.size));
        }
        op.advance();
    };
    const auto stats=mixed::runPreparedWithFallback(c.batches.size(),schedule.outer,cap,
        [&](size_t index){const auto kind=c.batches[index].kind;return kind==jpegRecipe||kind==cpuZstd||kind==cpuStore;},
        charge,cpu,prepareGpu,gpu,[](const Encoded&){return false;},write,compress,
        [](const Encoded& result){return result.needsCpu;});
    mixed::report("gsa-pack",stats,!device||device->onCpu(),schedule.outer,device?device->cpuJobs():1);
    for(const auto& state:hashes)check(!state,"Incomplete GSA1 CPU original hash");
    const auto index = c.serialize();
    Bytes footerData;
    put64(footerData, index.size());
    append(footerData, shp::sha(index));
    output.write(index);
    output.write(footerData);
    output.write(reinterpret_cast<const Byte*>(trailer), 8);
    output.finish();
}

// Keep results private until all selected members complete. Reserve original
// lengths from the index. Charge direct rasters on the single codec thread
// once the inner dimensions have been validated.
struct MemoryTarget {
    bool previews;
    vector<Preview> files;
    ReadOptions remaining;

    explicit MemoryTarget(bool display) : previews(display) {}
    bool direct(const Entry& e) const {
        return previews && (e.png || (e.bmp && !e.originalBmp));
    }
    void prepare(const Catalog& c, const Plan& plan, const ReadOptions& options) {
        remaining=options;
        for (size_t i=0; i<c.entries.size(); ++i) {
            const auto& e=c.entries[i];
            if (!plan.selected[i] || direct(e)) continue;
            remaining.requireBytes(e.size);
            remaining.maxBytes-=size_t(e.size);
        }
        files.resize(c.entries.size());
    }
    void accept(size_t id, const Entry& e, Preview result) {
        remaining.requireBytes(result.data.size());
        remaining.maxBytes-=result.data.size();
        if (!result.pixels()) {
            check(result.data.size()==e.size && shp::sha(result.data)==e.hash,
                  "Invalid GSA1 preview original");
            result.originalVerified=true;
        }
        files[id]=std::move(result);
    }
};

struct Sink {
    std::unique_ptr<Output> file;
    fs::path path;
    Wide written = 0;
    std::optional<shp::SHA> digest;
    Sink(Stage* stage, const Entry& e) {
        if (stage) {
            path = stage->child(e.name);
            file = std::make_unique<Output>(path);
        }
    }
};

struct Archive : Catalog {
    ArchiveInput file;

    explicit Archive(const fs::path& path, const ReadOptions& options) {
        options.checkpoint();
        packed=file.open(path);
        check(packed>=8+8+footer,"Missing or truncated GSA1 archive");
        auto signature = file.read(0,8);
        check(!std::memcmp(signature.data(), magic, 8), "Unknown GSA1 signature");
        const auto tail = file.read(packed-footer,footer);
        Reader r{tail};
        const Wide length = r.wide();
        const auto digest = r.digest();
        check(!std::memcmp(r.take(8), trailer, 8) && length >= 8 && length <= maxIndex &&
              length <= packed - footer - 8, "Invalid GSA1 footer");
        const Wide start = packed - footer - length;
        const auto index = file.read(start,U(length));
        check(shp::sha(index) == digest, "GSA1 index checksum mismatch");
        indexSha256=digest;
        parse(index, start, options);
    }

    void readPngDirectory(const ReadOptions& options) {
        // The PNG batch starts with a compact directory. Inspect it without
        // decoding pixels to distinguish originals from GSC1 raster records.
        for (const Batch& b : batches) if (b.kind == pictures) {
            options.checkpoint();
            const auto ranges = pieces(b);
            vector<U> expected;
            for (const auto& range : ranges) expected.push_back(range.size);
            const U head = 8 + U(expected.size()) * 4;
            check(b.stored >= head, "Truncated GPB1 directory");
            const auto bytes = file.read(b.wire,head);
            const auto lengths = pngBatchLengths(bytes.data(), bytes.size(), b.stored, expected);
            for (size_t i = 0; i < ranges.size(); ++i) {
                auto& e = entries[ranges[i].id];
                e.originalPng = !lengths[i];
                e.stored = (lengths[i] ? lengths[i] : expected[i]) + 4 + (i ? 0 : 8);
            }
        }
        // Keep listing GPU-independent. A BMP batch has a self-contained
        // header, whose original size and digest must agree with the index.
        for(const Batch& b:batches)if(b.kind==bitmap){
            options.checkpoint();
            const auto ranges=pieces(b);
            const auto hbytes=file.read(b.wire,U(source::headerBytes));
            const auto h=source::Header::read(hbytes.data(),hbytes.size(),b.stored);
            auto& e=entries[ranges.front().id];
            check(h.sourceMarker==source::bmpMarker&&h.original==b.raw&&h.digest==e.hash&&
                  ((h.method==source::bmpRaster&&b.stored<b.raw)||
                   (h.method==source::raw&&b.raw>maxBatch&&b.stored==b.raw+source::headerBytes)),
                  "Invalid GSA1 BMP source header");
            e.originalBmp=h.method==source::raw;
        }
        for(const Batch& b:batches)if(b.kind==jpegRecipe){
            options.checkpoint();
            const auto ranges=pieces(b);
            const auto hbytes=file.read(b.wire,U(source::headerBytes));
            const auto h=source::Header::read(hbytes.data(),hbytes.size(),b.stored);
            check(h.sourceMarker==source::imageMarker&&h.method==source::jpegCpu&&h.format==image_source::jpeg&&
                  h.original==b.raw&&h.digest==entries[ranges.front().id].hash,
                  "Invalid GSA1 JPEG source header");
        }
        for(const Batch& b:batches)if(b.kind==tiffRecipe){
            options.checkpoint();
            const auto ranges=pieces(b);
            const auto hbytes=file.read(b.wire,U(source::headerBytes));
            const auto h=source::Header::read(hbytes.data(),hbytes.size(),b.stored);
            check(h.sourceMarker==source::tiffMarker&&h.method==source::tiffRaster&&
                  h.original==b.raw&&h.digest==entries[ranges.front().id].hash,
                  "Invalid GSA1 TIFF source header");
        }

    }

    void restore(std::unique_ptr<Codec>& device, const fs::path& destination, const Plan& plan,
                 Operation& op, MemoryTarget* memory=nullptr, bool pipeline=true) {
        const auto& options=op.options;
        const auto jobs=options.jobs;
        const auto backend=options.backend;
        const auto& work=plan.work;
        if (memory) memory->prepare(*this,plan,options);
        options.checkpoint();
        std::unique_ptr<PngBatches> scratch;
        WorkBudget schedule{jobs,1};
        auto gpuScratch=[&]() -> PngBatches&{
            if(!device)device=std::make_unique<Codec>(backend,schedule.inner);
            if(!scratch)scratch=std::make_unique<PngBatches>(*device);
            scratch->track(&options);
            return *scratch;
        };
        auto cpuKind=[](const Batch& b){
            return b.kind==jpegRecipe||b.kind==cpuZstd||b.kind==cpuStore||
                   (b.kind==bitmap&&b.stored==b.raw+source::headerBytes);
        };
        const bool verify = !memory && destination.empty();
        op.start(verify ? Phase::verifying : Phase::decoding,*this,&plan);
        bool mixedCpu=false, imageWork=false;
        for (const auto i:work) {
            const auto& b=batches[i];
            mixedCpu |= cpuKind(b) || b.kind==tiffRecipe;
            imageWork |= !cpuKind(b);
        }
        if (imageWork) {
            if (device) schedule=budgetForInner(jobs,device->cpuJobs());
            else schedule=workBudget(jobs,backend);
        }

        std::unique_ptr<Stage> stage;
        if (!destination.empty()) {
            options.checkpoint();
            auto target = destination;
            if (target.filename().empty() && target != target.root_path()) target = target.parent_path();
            stage = std::make_unique<Stage>(target);
        }
        vector<size_t> made;
        if (stage) {
            for (size_t i = 0; i < entries.size(); ++i) {
                const auto& e = entries[i];
                if (e.directory && plan.required[i]) {
                    options.checkpoint();
                    stage->makeDirectory(e.name);
                    made.push_back(i);
                }
            }
        }
        vector<std::unique_ptr<Sink>> sinks(entries.size());
        std::mutex finish;
        auto write = [&](Piece p, const Byte* data) {
            options.checkpoint();
            const Entry& e = entries[p.id];
            auto& sink = sinks[p.id];
            if (!sink) sink = std::make_unique<Sink>(stage.get(), e);
            check(sink->written == p.offset && p.offset<=e.size && p.size<=e.size-p.offset,
                  "GSA1 destination offset mismatch");
            if (p.verified) {
                check(!p.offset && p.size==e.size && !sink->digest,"Invalid verified GSA1 range");
            } else {
                if (!sink->digest) sink->digest.emplace();
                options.tracked(Backend::cpu,Phase::verifying,p.size,[&] {sink->digest->add(data,p.size);});
            }
            if (sink->file) sink->file->write(data, p.size);
            if (memory && p.size) {
                auto& dataOut=memory->files[p.id].data;
                if (!p.offset) dataOut.resize(size_t(e.size));
                std::memcpy(dataOut.data()+size_t(p.offset),data,p.size);
            }
            sink->written += p.size;
            const bool complete = sink->written == e.size;
            if (complete) {
                if (!p.verified && sink->digest->end()!=e.hash)
                    throw Error("GSA1 SHA-256 mismatch: " + e.name);
                if (stage) {
                    std::lock_guard<std::mutex> lock(finish);
                    stage->finishFile(*sink->file, sink->path, e.mode);
                }
                if (memory) memory->files[p.id].originalVerified=true;
                sink.reset();
            }
            op.step(p.id, e.name, verify ? "SHA-256 校验" : "还原并校验",
                          complete ? 1. : double(p.offset + p.size) / double(e.size));
        };
        parallel(entries.size(), jobs, [&](size_t i) {
            const Entry& e = entries[i];
            if (!e.directory && !e.size && plan.selected[i]) write({i, 0, 0, 0}, nullptr);
        });
        struct Ready {
            size_t index;
            vector<Piece> ranges;
            Bytes data;
            std::optional<source::TiffReplay> tiff;
        };
        // Every scheduler consumes the same ordered set of unique batch IDs.
        auto load=[&](size_t i){
            options.checkpoint();
            const auto index=work[i];
            const auto& b=batches[index];
            auto ranges=pieces(b);
            auto data=options.tracked(Backend::cpu,Phase::reading,b.stored,[&] {
                return file.read(b.wire,b.stored);
            });
            options.tracked(Backend::cpu,Phase::verifying,b.stored,[&] {
                check(shp::sha(data)==b.hash,"GSA1 batch checksum mismatch");
            });
            // A STORE record covering exactly one complete file has the
            // same bytes for both declarations. Check both against that SHA.
            if (b.kind==cpuStore && ranges.size()==1 && ranges.front().offset==0 &&
                ranges.front().size==entries[ranges.front().id].size) {
                auto& p=ranges.front();
                check(b.hash==entries[p.id].hash,"GSA1 stored member checksum mismatch");
                p.verified=true;
            }
            options.checkpoint();
            std::optional<source::TiffReplay> tiff;
            if(b.kind==tiffRecipe) tiff=source::inspectTiffRecipe(data,b.raw,&entries[ranges.front().id].hash);
            return Ready{index,std::move(ranges),std::move(data),std::move(tiff)};
        };
        const bool overlap=pipeline && schedule.outer>=3 && work.size()>1;
        auto save = [&](vector<Piece> ranges, Bytes raw, vector<Bytes> images, unsigned workers,
                        std::optional<source::TiffReplay> tiff={}) {
            if(tiff)source::validateTiffOriginal(raw,*tiff,false);
            auto emit=[&](size_t i) {
                auto p = ranges[i];
                if (!images.empty()) check(images[i].size() == p.size, "GSA1 PNG length mismatch");
                if (!plan.selected[p.id]) return;
                if (memory && memory->direct(entries[p.id])) {
                    op.step(p.id,entries[p.id].name,"预览",1);
                    return;
                }
                write(p, images.empty() ? raw.data() + p.pos : images[i].data());
            };
            if (stage) {
                Wide outputBytes=0;
                for (const auto& p:ranges) if (plan.selected[p.id]) outputBytes+=p.size;
                options.tracked(Backend::cpu,Phase::writing,outputBytes,[&] {
                    parallel(ranges.size(),workers,emit);
                });
            } else parallel(ranges.size(),workers,emit);
            op.advance();
        };
        auto acceptDigest=[&](Piece& p,const Hash& hash) {
            const auto& entry=entries[p.id];
            if (p.offset || p.size!=entry.size || hash!=entry.hash)
                throw Error("GSA1 SHA-256 mismatch: "+entry.name);
            p.verified=true;
        };
        auto decodeDevice=[&](Ready& packet,Bytes& raw,vector<Bytes>& images){
            options.checkpoint();
            const auto& b=batches[packet.index];
            const auto& data=packet.data;auto& ranges=packet.ranges;
            const bool large=b.raw>maxBatch;
            check(!cpuKind(b),"Ordinary GSA1 block dispatched to image codec");
            auto& png=gpuScratch();auto& codec=*device;
            if (b.kind == ordinary) {
                const auto frame = Frame::read(data.data(), data.size());
                check(frame.mode == Frame::bytes && frame.size == b.raw, "Unexpected GSA1 inner frame");
                png.makeRoom(2ull * b.raw + (2u << 20));
                raw=options.tracked(codec.backend(),Phase::decoding,data.size(),[&] {
                    return codec.decode(data.data(),data.size());
                });
                check(raw.size() == b.raw, "GSA1 decoded length mismatch");
            } else if(b.kind==bitmap){
                check(ranges.size()==1,"Invalid GSA1 BMP batch count");
                const auto h=source::Header::read(data.data(),data.size(),data.size());
                check((h.method==source::bmpRaster&&b.stored<b.raw)||
                      (h.method==source::raw&&large&&b.stored==b.raw+source::headerBytes),
                      "Invalid GSA1 BMP record method");
                if (memory && memory->previews) {
                    const auto id=ranges.front().id;
                    auto result=source::previewBmp(codec,data,b.raw,entries[id].hash,memory->remaining);
                    memory->accept(id,entries[id],std::move(result));
                    return;
                }
                raw=source::restoreBmpSource(codec,png,data,b.raw,entries[ranges.front().id].hash,options);
                check(raw.size()==b.raw,"GSA1 BMP decoded length mismatch");
                // The BMP decoder checks the entire reconstructed original
                // against its header, which must match the member SHA.
                ranges.front().verified=true;
            } else if(b.kind==tiffRecipe){
                check(ranges.size()==1&&bool(packet.tiff),"Invalid prepared GSA1 TIFF batch");
                raw=options.tracked(codec.backend(),Phase::decoding,data.size(),[&] {
                    return source::restoreTiffRecipe(codec,png,data,*packet.tiff);
                });
                check(raw.size()==b.raw,"Invalid restored TIFF length");
            } else {
                vector<U> sizes;
                for (const auto& p : ranges) sizes.push_back(p.size);
                if (memory && memory->previews) {
                    vector<bool> requested;
                    for (const auto& p:ranges) requested.push_back(plan.selected[p.id]);
                    auto results=png.preview(data,sizes,requested,memory->remaining);
                    for (size_t i=0;i<ranges.size();++i) if (requested[i]) {
                        const auto id=ranges[i].id;
                        memory->accept(id,entries[id],std::move(results[i]));
                    }
                    return;
                }
                vector<OriginalDigest> digests;
                images = png.decode(data,sizes,&digests);
                check(images.size() == ranges.size(), "GSA1 PNG count mismatch");
                if (!digests.empty()) {
                    check(digests.size()==ranges.size(),"GSA1 PNG digest count mismatch");
                    for (size_t i=0;i<ranges.size();++i)
                        if (plan.selected[ranges[i].id]) acceptDigest(ranges[i],digests[i]);
                }
            }
        };
        if(mixedCpu){
            // Freeze eligibility before any producer starts. Initializing a
            // device just for host-resident digests costs much more than the
            // saved hash time. An explicit diagnostic request may force it.
            const bool allowDeviceChecks=options.digests==DigestPolicy::gpu ||
                (device ? !device->onCpu() : imageWork && backend!=Backend::cpu);
            struct Decoded{vector<Piece> ranges;Bytes raw;vector<Bytes> images;Bytes encoded;
                           std::optional<source::TiffReplay> tiff;bool hashOnOwner=false;};
            auto complete=[&](const Piece& p) {
                return !p.verified && plan.selected[p.id] && !p.offset && p.size==entries[p.id].size;
            };
            // Only a whole member has an independent digest. Check these
            // on the producers before handing bytes to the ordered writer.
            // Split members always flow through the streaming sink in order.
            auto verifyGroup=[&](Decoded& result) {
                size_t count=0,longest=0;
                Wide bytes=0;
                for (const auto& p:result.ranges) if (complete(p)) {
                    ++count;
                    longest=std::max(longest,size_t(p.size));
                    bytes+=p.size;
                }
                if (!count) return;
                if (allowDeviceChecks && deviceDigestCandidate(options,count,longest,bytes)) {
                    result.hashOnOwner=true;
                    return;
                }
                const unsigned helpers=work.size()==1 && bytes>=(256u<<10)?jobs:1;
                options.tracked(Backend::cpu,Phase::verifying,bytes,[&] {
                    parallel(result.ranges.size(),helpers,[&](size_t i) {
                        options.checkpoint();
                        auto& p=result.ranges[i];
                        if (complete(p)) acceptDigest(p,shp::sha(result.raw.data()+p.pos,p.size));
                    });
                });
            };
            auto cpu=[&](size_t i){
                auto packet=load(i);const auto& b=batches[packet.index];
                Bytes raw;
                if(b.kind==cpuZstd||b.kind==cpuStore){
                    raw=options.tracked(Backend::cpu,Phase::decoding,b.stored,[&] {
                        return cpu_block::decode(std::move(packet.data),b.kind,b.raw);
                    });
                }else{
                    check(packet.ranges.size()==1,"Invalid GSA1 image source batch count");
                    const auto& digest=entries[packet.ranges.front().id].hash;
                    raw=options.tracked(Backend::cpu,Phase::verifying,b.raw,[&] {
                        if(b.kind==jpegRecipe)return source::restoreJpegRecipe(packet.data,b.raw,digest);
                        return source::restoreStoredBmpSource(packet.data,b.raw,digest);
                    });
                    // Both decoders validate the full original and require
                    // the envelope digest to match the member's digest.
                    packet.ranges.front().verified=true;
                }
                check(raw.size()==b.raw,"Invalid GSA1 CPU original length");
                Decoded result{std::move(packet.ranges),std::move(raw),{},{},{}};
                verifyGroup(result);
                return result;
            };
            auto prepareGpu=[&](size_t i){
                auto packet=load(i);return Decoded{std::move(packet.ranges),{},{},std::move(packet.data),std::move(packet.tiff)};
            };
            auto gpu=[&](size_t i,std::optional<Decoded> prior){
                check(bool(prior),"GSA1 GPU restore packet not prepared");
                if (prior->hashOnOwner) {
                    if (!device) device=std::make_unique<Codec>(backend,schedule.inner);
                    vector<View> originals;
                    for (const auto& p:prior->ranges)
                        if (complete(p)) originals.push_back({prior->raw.data()+p.pos,p.size});
                    const auto hashes=originalDigests(*device,originals,options);
                    size_t next=0;
                    for (auto& p:prior->ranges)
                        if (complete(p)) acceptDigest(p,hashes.at(next++));
                    return std::move(*prior);
                }
                Ready packet{work[i],std::move(prior->ranges),std::move(prior->encoded),std::move(prior->tiff)};
                Bytes raw;vector<Bytes> images;decodeDevice(packet,raw,images);
                return Decoded{std::move(packet.ranges),std::move(raw),std::move(images),{},std::move(packet.tiff)};
            };
            const size_t cap=mixed::budget(shlimit::budgetBytes());
            const auto stats=mixed::runPrepared(work.size(),schedule.outer,cap,
                [&](size_t i){return cpuKind(batches[work[i]]);},
                [&](size_t i){
                    const auto& b=batches[work[i]];
                    const size_t weight=3ull*b.raw+b.stored+(1u<<20);
                    return b.raw>maxBatch?std::max(weight,cap+1):weight;
                },cpu,prepareGpu,gpu,[](const Decoded& result){return result.hashOnOwner;},
                [&](size_t,Decoded result){
                    const auto writers=work.size()==1 && stage ? jobs : 1;
                    save(std::move(result.ranges),std::move(result.raw),std::move(result.images),
                         writers,std::move(result.tiff));
                });
            // The pack's readback can reuse an initialized image codec even
            // when every selected batch is ordinary/stored. No inner worker
            // is invoked in that case; report the effective reservation.
            mixed::report(verify?"gsa-verify":"gsa-unpack",stats,device&&device->onCpu(),schedule.outer,
                          imageWork&&device?device->cpuJobs():1);
        }else{
            // Read ahead one selected batch. A large BMP runs alone.
            std::future<Ready> pending;
            std::future<void> finished;
            for (size_t i=0; i<work.size(); ++i) {
                const bool large=batches[work[i]].raw>maxBatch;
                if (large && finished.valid()) finished.get();
                auto packet=pending.valid()?pending.get():load(i);
                if (!large && schedule.outer>1 && i+1<work.size() && batches[work[i+1]].raw<=maxBatch)
                    pending=std::async(std::launch::async,load,i+1);
                const auto workers=schedule.outer-unsigned(pending.valid());
                Bytes raw;
                vector<Bytes> images;
                decodeDevice(packet,raw,images);
                if (finished.valid()) finished.get();
                if (overlap && !large) {
                    finished=std::async(std::launch::async,save,std::move(packet.ranges),
                                        std::move(raw),std::move(images),workers-1,std::move(packet.tiff));
                } else {
                    save(std::move(packet.ranges),std::move(raw),std::move(images),workers,std::move(packet.tiff));
                }
            }
            if (finished.valid()) finished.get();
        }
        options.checkpoint();
        for (const auto& file : sinks) check(!file, "Truncated GSA1 member");
        if (memory) {
            for (size_t i=0; i<entries.size(); ++i) if (plan.selected[i] && !entries[i].directory) {
                const auto& value=memory->files[i];
                check(value.pixels() || (value.originalVerified && value.data.size()==entries[i].size),
                      "Incomplete GSA1 memory result");
            }
        }

        if (stage) {
            for (auto i = made.rbegin(); i != made.rend(); ++i) {
                options.checkpoint();
                check(stage->directoryMode(entries[*i].name, entries[*i].mode),
                      "GSA1 directory permissions failed");
            }
            options.report(Phase::publishing);
            stage->commit(stage->dir);
        }
    }
};

} // namespace

Summary visit(const fs::path& path, const std::function<void(const Summary&)>& begin,
              const std::function<void(size_t,const Member&)>& entry) {
    return visit(path,begin,entry,ReadOptions{});
}

Summary visit(const fs::path& path, const std::function<void(const Summary&)>& begin,
              const std::function<void(size_t,const Member&)>& entry, const ReadOptions& request) {
    return runTask(TaskKind::listArchive,request,[&](const ReadOptions& options) {
        if (options.usage) *options.usage={};
        options.report(Phase::scanning);
        Archive a(path,options);
        check(!options.expectedIndex || *options.expectedIndex==a.indexSha256,
              "GSA1 archive changed since listing");
        a.readPngDirectory(options);
        Summary info{a.entries.size(), a.batches.size(), a.original, a.packed};
        info.indexSha256=a.indexSha256;
        begin(info);
        for (size_t i=0;i<a.entries.size();++i) {
            options.checkpoint();
            const auto& e = a.entries[i];
            entry(i, {e.name, e.hash, e.size, e.stored, e.mode, e.directory, e.png, e.originalPng, e.bmp, e.originalBmp,e.jpeg,e.tiff,e.cpuCompressed,e.cpuStored,e.legacyBytes});
            if ((i+1)%256==0 || i+1==a.entries.size()) options.report(Phase::reading,i+1,a.entries.size());
        }
        options.checkpoint();
        return info;
    });
}

namespace {
void validate(const ReadOptions& options) {
    if (options.usage) *options.usage={};
    options.checkpoint();
    check(options.jobs && options.jobs<=shjobs::limit,"Invalid GSA1 job count");
    options.report(Phase::scanning);
}

Summary packImpl(const fs::path& output, const vector<string>& sources, bool fast, bool cpuJpeg, Operation op) {
    validate(op.options);
    check(!sources.empty() && !(fast && cpuJpeg),"Invalid GSA1 pack request");
    const auto jobs=op.options.jobs;
    const auto backend=op.options.backend;

    std::unique_ptr<Codec> codec;
    DeviceUsage usage(op.options,codec);
    Catalog c;
    // Choosing the automatic device can load a driver. Defer it until
    // the scan has found a candidate that actually needs an image codec.
    scan(c,sources,jobs,codec,fast,cpuJpeg,backend,op.options);
    op.options.checkpoint();
    op.total=c.batches.size()*2;
    const bool imageWork=std::any_of(c.batches.begin(),c.batches.end(),[](const Batch& b){
        return b.kind==ordinary || b.kind==pictures || b.kind==bitmap || b.kind==tiffRecipe;
    });
    const auto schedule=imageWork && codec ? budgetForInner(jobs,codec->cpuJobs())
                                           : workBudget(jobs,backend,imageWork);
    Stage stage(output);
    auto path = stage.dir / "bundle";
    Output file(path, 0644);

    op.start(Phase::encoding,c);

    writeArchive(c, codec, file, jobs, fast,backend,schedule,op);

    op.options.report(Phase::reading);
    Archive saved(path,op.options);
    check(saved.original == c.original && saved.entries.size() == c.entries.size(),
          "GSA1 index readback mismatch");
    for (size_t i = 0; i < c.entries.size(); ++i) {
        op.options.checkpoint();
        const auto& a = c.entries[i];
        const auto& b = saved.entries[i];
        check(a.name == b.name && a.mode == b.mode && a.directory == b.directory &&
              a.size == b.size && a.hash == b.hash, "GSA1 member readback mismatch");
    }
    ReadOptions readback;
    readback.cancelled=op.options.cancelled;
    saved.restore(codec, {}, Plan(saved,{},readback,false), op, nullptr, PngBatches::pipeline(fast));
    saved.file.close();
    op.options.report(Phase::publishing);
    stage.commit(path);

    return {c.entries.size(), c.batches.size(), saved.original, saved.packed,
            codec?codec->devicePeak():0, codec&&!codec->onCpu()?codec->limit():0,
            codec?codec->backend():Backend::automatic,saved.indexSha256};
}

Summary restoreImpl(const fs::path& path, const fs::path& destination, const Selection& names, Operation op) {
    validate(op.options);

    Archive archive(path,op.options);
    Plan plan(archive,names,op.options,false);
    op.total=plan.work.size();
    std::unique_ptr<Codec> codec;
    DeviceUsage usage(op.options,codec);
    archive.restore(codec,destination,plan,op);

    return {archive.entries.size(), archive.batches.size(), archive.original, archive.packed,
            codec?codec->devicePeak():0, codec&&!codec->onCpu()?codec->limit():0,
            codec?codec->backend():Backend::automatic,archive.indexSha256};
}

template<class Result>
vector<Result> readMemoryImpl(const fs::path& path, const Selection& names, const ReadOptions& options, bool single) {
    validate(options);
    Archive archive(path,options);
    Plan plan(archive,names,options,single);
    Operation op{options};
    op.total=plan.work.size();
    constexpr bool display=std::is_same_v<Result,PreviewEntry>;
    MemoryTarget target(display);
    std::unique_ptr<Codec> codec;
    DeviceUsage usage(options,codec);
    archive.restore(codec,{},plan,op,&target);
    vector<Result> result;
    for (size_t i=0; i<archive.entries.size(); ++i) if (plan.selected[i]) {
        auto& e=archive.entries[i];
        auto& value=target.files[i];
        if constexpr (display) {
            if (!e.directory) result.push_back({std::move(e.name),std::move(value)});
        } else {
            result.push_back({std::move(e.name),e.mode,e.directory,std::move(value.data)});
        }
    }
    options.checkpoint();
    return result;
}

template<class Result>
vector<Result> readMemory(const fs::path& path, const Selection& names, const ReadOptions& options, bool single) {
    constexpr auto kind=std::is_same_v<Result,PreviewEntry>?TaskKind::previewArchive:TaskKind::readArchive;
    return runTask(kind,options,[&](const ReadOptions& task) {
        return readMemoryImpl<Result>(path,names,task,single);
    });
}
} // namespace

Summary pack(const fs::path& output, const vector<string>& sources, unsigned jobs,
             bool fast, bool cpuJpeg, Backend backend) {
    ReadOptions options;
    options.jobs=jobs;
    options.backend=backend;
    return pack(output,sources,options,fast,cpuJpeg);
}

Summary pack(const fs::path& output, const vector<string>& sources, const ReadOptions& options,
             bool fast, bool cpuJpeg) {
    return runTask(TaskKind::encodeArchive,options,[&](const ReadOptions& task) {
        return packImpl(output,sources,fast,cpuJpeg,{task});
    });
}

Summary restore(const fs::path& path, const fs::path& destination, const string& selection,
                unsigned jobs, Backend backend) {
    return restoreSelected(path,destination,selection.empty()?Selection{}:Selection{selection},jobs,backend);
}

Summary restoreSelected(const fs::path& path, const fs::path& destination, const Selection& names,
                        unsigned jobs, Backend backend) {
    ReadOptions options;
    options.jobs=jobs;
    options.backend=backend;
    return restoreSelected(path,destination,names,options);
}

Summary restoreSelected(const fs::path& path, const fs::path& destination, const Selection& names,
                        const ReadOptions& options) {
    return runTask(destination.empty()?TaskKind::verifyArchive:TaskKind::decodeArchive,options,
        [&](const ReadOptions& task) { return restoreImpl(path,destination,names,{task}); });
}

Bytes readFile(const fs::path& path, const string& name, const ReadOptions& options) {
    auto result=readMemory<MemoryEntry>(path,{name},options,true);
    return std::move(result.at(0).data);
}

vector<MemoryEntry> readSelected(const fs::path& path, const Selection& names, const ReadOptions& options) {
    return readMemory<MemoryEntry>(path,names,options,false);
}

Preview preview(const fs::path& path, const string& name, const ReadOptions& options) {
    auto result=readMemory<PreviewEntry>(path,{name},options,true);
    return std::move(result.at(0).image);
}

vector<PreviewEntry> previewSelected(const fs::path& path, const Selection& names, const ReadOptions& options) {
    return readMemory<PreviewEntry>(path,names,options,false);
}
} // namespace mica::gsc::gsa1
