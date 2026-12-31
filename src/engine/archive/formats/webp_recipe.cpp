// W1 reproduces the exact VP8L bitstream and retains RIFF metadata.
#include "recipe.hpp"
#include "../../common/webp_progress.hpp"
#include <webp/decode.h>
#include <webp/encode.h>
#include <atomic>

namespace shp::recipes {
namespace {
struct WebConfig { int method, quality; };
// Append only. Existing indices are persisted in archived recipes.
constexpr WebConfig choices[] = {{6,100},{4,80},{4,75},{6,80},{4,100},{4,70}};
constexpr unsigned webCount = sizeof(choices)/sizeof(choices[0]);

// Nothing from a recipe reaches WebPConfig except a checked index into choices.
struct WebEncoder {
    WebPPicture pic{};
    WebPMemoryWriter writer{};
    WebEncoder() {
        check(WebPPictureInit(&pic));
        WebPMemoryWriterInit(&writer);
    }
    ~WebEncoder() { WebPPictureFree(&pic); WebPMemoryWriterClear(&writer); }
    WebEncoder(const WebEncoder&) = delete;
    void run(const Picture& p, unsigned index) {
        check(index < webCount);
        WebPConfig cfg;
        check(WebPConfigInit(&cfg));
        cfg.lossless = 1;
        cfg.exact = 1;
        cfg.thread_level = 1;
        cfg.method = choices[index].method;
        cfg.quality = float(choices[index].quality);
        pic.use_argb = 1;
        pic.width = int(p.w);
        pic.height = int(p.h);
        pic.progress_hook=reportWebPProgress;
        pic.user_data=currentCodecProgress;
        pic.writer = WebPMemoryWrite;
        pic.custom_ptr = &writer;
        check(WebPPictureImportRGB(&pic,p.rgb.data(),pic.width*3) && WebPEncode(&cfg,&pic));
        check(writer.size >= 20 && writer.size <= maxFile && tag(writer.mem+12,"VP8L"));
    }
};

// Allow only unanimated, opaque VP8L plus ordinary metadata chunks. Preserve
// metadata in place (including each RIFF padding byte), never a second image.
void checkWebMeta(const uint8_t* data, size_t n, bool before, const Picture& p) {
    size_t off = 0;
    while (off < n) {
        check(n-off >= 8);
        const auto* q = data+off;
        const size_t len = le(q+4);
        check(len <= n-off-8 && len+(len&1) <= n-off-8);
        if (before && !off) {
            check(tag(q,"VP8X") && len == 10 && !(q[8] & 0x12));
            check(((le(q+12) & 0xffffffu)+1) == p.w && (le(q+14) >> 8)+1 == p.h);
        } else {
            check(tag(q,"EXIF") || tag(q,"ICCP") || tag(q,"XMP "));
        }
        off += 8+len+(len&1);
    }
}
} // namespace

Bytes webRestore(const Picture& p, const Bytes& recipe) {
    check(p.w <= WEBP_MAX_DIMENSION && p.h <= WEBP_MAX_DIMENSION);
    Reader r{recipe, head};
    size_t a = r.number();
    const auto* before = r.take(a);
    size_t b = r.left();
    const auto* after = r.take(b);
    check(a + b <= maxMeta && (!b || a));
    checkWebMeta(before,a,true,p);
    checkWebMeta(after,b,false,p);
    WebEncoder enc;
    enc.run(p,recipe[2]);
    const auto& w = enc.writer;
    check(w.size+a+b == le(recipe.data()+3));
    Bytes result;
    result.reserve(w.size+a+b);
    text(result,"RIFF");
    put(result,uint32_t(w.size+a+b-8));
    text(result,"WEBP");
    result.insert(result.end(),before,before+a);
    result.insert(result.end(),w.mem+12,w.mem+w.size);
    result.insert(result.end(),after,after+b);
    return result;
}

bool webIdentify(const Bytes& file, Picture& p, Bytes& recipe, std::chrono::steady_clock::time_point until) {
    if (file.size() < 25 || !tag(file.data(),"RIFF") || !tag(file.data()+8,"WEBP") || le(file.data()+4) != file.size()-8)
        return false;
    WebPBitstreamFeatures features{};
    if (WebPGetFeatures(file.data(),file.size(),&features) != VP8_STATUS_OK ||
        features.has_alpha || features.has_animation || features.format != 2 ||
        !sizeOK(features.width,features.height)) return false;
    p.w = uint32_t(features.width);
    p.h = uint32_t(features.height);
    size_t i = 12;
    while (i+8 <= file.size() && !tag(file.data()+i,"VP8L")) {
        size_t len = le(file.data()+i+4);
        if (len > maxMeta) return false;
        i += 8+len+(len&1);
    }
    if (i+8 > file.size()) return false;
    size_t bytes = le(file.data()+i+4);
    if (bytes > file.size()-i-8) return false;
    size_t end = i+8+bytes+(bytes&1);
    if (end > file.size() || i-12+file.size()-end > maxMeta) return false;
    recipe = header('W',0,file);
    put(recipe,uint32_t(i-12));
    recipe.insert(recipe.end(),file.begin()+12,file.begin()+i);
    recipe.insert(recipe.end(),file.begin()+end,file.end());
    checkWebMeta(file.data()+12,i-12,true,p);
    checkWebMeta(file.data()+end,file.size()-end,false,p);
    p.rgb.resize(size_t(p.w)*p.h*3);
    if (!WebPDecodeRGBInto(file.data(),file.size(),p.rgb.data(),p.rgb.size(),int(p.w*3)))
        return false;

    // A hit changes only the next search order, never the acceptance criterion.
    // Keep separate recommendations for plain WebP and metadata-bearing files.
    static std::atomic<unsigned> hints[2]{};
    auto& hint = hints[i>12];
    const unsigned preferred = hint.load(std::memory_order_relaxed);
    for (unsigned j=0; j<webCount; ++j) {
        if (std::chrono::steady_clock::now()>=until) break;
        const unsigned id = j==0 ? preferred : j<=preferred ? j-1 : j;
        if (p.w*p.h > 4000000 && id>2 && id!=preferred) continue;
        recipe[2] = uint8_t(id);
        CodecProgress attempt("核对 WebP",j,webCount);
        try {
            if (restore(p,recipe) == file) {
                hint.store(id,std::memory_order_relaxed);
                return true;
            }
        } catch (const std::runtime_error&) { /* Try the next known preset. */ }
    }
    return false;
}
} // namespace shp::recipes
