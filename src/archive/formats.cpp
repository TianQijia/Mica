#include "../image_limits.hpp"
#include "formats.hpp"
#include "codec_progress.hpp"

#include <webp/decode.h>
#include <webp/encode.h>
#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <stdexcept>

namespace shp {
#ifdef SHP_PNG_NG
Bytes ngRows(const Bytes&,size_t,size_t,int,int,int,const Bytes*);
#endif
namespace {
constexpr size_t maxFile = 512u * 1024 * 1024;
constexpr size_t maxMeta = 4u * 1024 * 1024;
bool sizeOK(uint32_t w, uint32_t h) {
    return shlimit::dimensions(w,h);
}
void check(bool ok) {
    if (!ok) throw std::runtime_error("Invalid or unsupported picture recipe");
}
uint32_t crc(const uint8_t* p, size_t size) {
    return uint32_t(crc32(0, p, uInt(size)));
}
uint32_t le(const uint8_t* p) {
    return p[0] | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
void put(Bytes& b, uint32_t n) {
    for (int k=0; k<4; ++k) b.push_back(uint8_t(n >> (8*k)));
}
void text(Bytes& b, const char* s) {
    b.insert(b.end(), s, s+4);
}
bool tag(const uint8_t* p, const char* s) {
    return !std::memcmp(p, s, 4);
}
struct Reader {
    const Bytes& b;
    size_t at;
    size_t left() const { return b.size()-at; }
    const uint8_t* take(size_t n) {
        check(n <= left());
        auto result = b.data()+at;
        at += n;
        return result;
    }
    uint32_t number() { return le(take(4)); }
};

// The recipe keeps the original metadata and verification fields. The actual
// image payload is always regenerated from RGB with a fixed encoder preset.
Bytes header(uint8_t format, uint8_t preset, const Bytes& file) {
    Bytes r{format, 1, preset};
    put(r, uint32_t(file.size()));
    put(r, crc(file.data(), file.size()));
    return r;
}
constexpr size_t head = 11;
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
    if (file.size() < 25 || !tag(file.data()+8,"WEBP") || le(file.data()+4) != file.size()-8)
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
        CodecProgress attempt("核对 WebP",j,webCount,double(j)/webCount,1./webCount);
        try {
            if (restore(p,recipe) == file) {
                hint.store(id,std::memory_order_relaxed);
                return true;
            }
        } catch (const std::runtime_error&) { /* Try the next known preset. */ }
    }
    return false;
}

// PNG: store row filter choices, split positions, codec profile and non-image
// chunks. The filtered stream and every IDAT are regenerated from RGB.
constexpr uint8_t signature[] = {137,80,78,71,13,10,26,10};
uint32_t be(const uint8_t* p) {
    return uint32_t(p[0])<<24 | uint32_t(p[1])<<16 | uint32_t(p[2])<<8 | p[3];
}
void putBE(Bytes& b, uint32_t n) {
    for (int k=3; k>=0; --k) b.push_back(uint8_t(n >> (8*k)));
}
void pngChunk(Bytes& out, const char* type, const uint8_t* data, size_t n) {
    putBE(out,uint32_t(n));
    const auto start = out.size();
    text(out,type);
    if (n) out.insert(out.end(),data,data+n);
    putBE(out,crc(out.data()+start,4+n));
}
size_t pngPart(const uint8_t* q, size_t left) {
    check(left >= 12);
    const size_t n = be(q);
    check(n <= left-12 && crc(q+4,4+n)==be(q+8+n));
    return n+12;
}
void pngExtras(const uint8_t* q, size_t length) {
    while (length) {
        const size_t n = pngPart(q,length);
        const auto* type = q+4;
        check((type[0]&32 || tag(type,"PLTE")) && !tag(type,"acTL") &&
              !tag(type,"fcTL") && !tag(type,"fdAT") && !tag(type,"tRNS"));
        q += n;
        length -= n;
    }
}

// Encode and decode the five standard 8-bit scanline filters. Reconstruct
// byte samples directly, avoiding ICC/gamma transforms by client libraries.
uint8_t predicted(unsigned filter, const uint8_t* row, const uint8_t* up,
                  size_t x, unsigned channels) {
    int a = x>=channels ? row[x-channels] : 0;
    int b = up ? up[x] : 0;
    int c = up && x>=channels ? up[x-channels] : 0;
    switch(filter) {
        case 0: return 0;
        case 1: return uint8_t(a);
        case 2: return uint8_t(b);
        case 3: return uint8_t((a+b)/2);
        default: {
            int da=std::abs(b-c), db=std::abs(a-c), dc=std::abs(a+b-2*c);
            return uint8_t(da<=db && da<=dc ? a : db<=dc ? b : c);
        }
    }
}
Bytes pngFilter(const Picture& p, const uint8_t* filters, unsigned channels, const Bytes& alpha,
                const Bytes* expected) {
    const size_t width = size_t(p.w)*channels;
    // When identifying a PNG, compare one row at a time with the inflated
    // IDAT. Do not allocate a second full filtered canvas just for equality.
    if(expected)check(expected->size()==(width+1)*p.h);
    Bytes raw((width+1)*(expected?1:p.h)), row(width), previous(width);
    const auto* in = p.rgb.data();
    for (size_t y=0; y<p.h; ++y) {
        auto* out = raw.data()+(expected?0:y*(width+1));
        const unsigned f = filters[y];
        check(f<=4);
        *out++ = uint8_t(f);
        for (size_t i=0; i<width; ++i) {
            if (channels==4 && (i&3)==3)
                row[i] = alpha.empty() ? 255 : alpha[y*p.w+i/4];
            else row[i] = *in++;
            *out++ = uint8_t(row[i]-predicted(f,row.data(),previous.data(),i,channels));
        }
        if(expected)check(!std::memcmp(raw.data(),expected->data()+y*(width+1),width+1));
        row.swap(previous);
    }
    return raw;
}
void pngPixels(const Bytes& raw, Picture& p, Bytes& filters, unsigned channels, Bytes& alpha) {
    const size_t width = size_t(p.w)*channels;
    Bytes row(width), previous(width);
    p.rgb.resize(size_t(p.w)*p.h*3);
    if (channels==4) alpha.resize(size_t(p.w)*p.h);
    auto* out = p.rgb.data();
    const auto* in = raw.data();
    for (size_t y=0; y<p.h; ++y) {
        const auto f = *in++;
        check(f<=4);
        filters.push_back(f);
        for (size_t i=0; i<width; ++i) {
            row[i] = uint8_t(*in++ + predicted(f,row.data(),previous.data(),i,channels));
            if (channels==4 && (i&3)==3) alpha[y*p.w+i/4]=row[i];
            else *out++ = row[i];
        }
        row.swap(previous);
    }
}
// IDs are persisted in PNG recipes. Never reorder older entries.
struct DeflateProfile { int level, strategy, flevel, memory=8; bool ng=false; };
constexpr DeflateProfile profiles[] = {
    {6,Z_FILTERED,2}, {6,0,2}, {3,0,1}, {9,Z_FILTERED,3}, {9,0,3},
    {1,0,0}, {0,0,0}, {1,Z_RLE,0}, {2,0,1}, {5,0,1}, {4,0,1},
    {8,0,3}, {7,0,3}, {5,Z_FILTERED,1}, {4,Z_FILTERED,1},
    {6,Z_FILTERED,2,9}, {6,0,2,9}, {9,Z_FILTERED,3,9}, {9,0,3,9},
    {1,Z_FILTERED,0,9,true}, {6,Z_FILTERED,2,9,true}, {9,Z_FILTERED,3,9,true},
    {6,Z_FILTERED,2,8,true},{9,Z_FILTERED,3,8,true},{6,0,2,9,true},
    {6,0,2,8,true},{2,Z_FILTERED,1,9,true},{3,Z_FILTERED,1,9,true},
    // More than one compressor/strategy emits a 78 01 header. A common
    // screenshot/export profile uses Z_RLE with a 32K literal buffer.
    {6,Z_RLE,0,9}, {1,Z_DEFAULT_STRATEGY,0,9}
};
constexpr unsigned count = sizeof(profiles)/sizeof(profiles[0]);
Bytes deflateRows(const Bytes& raw, unsigned id, size_t n, uint8_t cmf, uint8_t flg,size_t stride,const Bytes* expected=nullptr) {
    check(id<count && profiles[id].flevel == int(flg>>6) &&
          (cmf&15)==8 && cmf<=0x78 && !(flg&32) && (256*cmf+flg)%31==0);
    check(n>=6 && n<=compressBound(raw.size())+1024);
    const auto& cfg = profiles[id];
    if(cfg.ng){
#ifdef SHP_PNG_NG
        return ngRows(raw,stride,n,cfg.level,cfg.strategy,cfg.memory,expected);
#else
        (void)stride;
        return {};
#endif
    }
    Bytes result(n+1);
    z_stream s{};
    check(deflateInit2(&s,cfg.level,Z_DEFLATED,15,cfg.memory,cfg.strategy)==Z_OK);
    s.next_in = const_cast<uint8_t*>(raw.data());
    s.avail_in = uInt(raw.size());
    s.next_out = result.data();
    s.avail_out = uInt(result.size());
    // Limit output, not input. A highly repetitive stream can consume a
    // large number of rows before emitting its first complete deflate block.
    if (expected && n>8192) {
        s.avail_out=8192;
        const int status=deflate(&s,Z_FINISH);
        if(status!=Z_OK || s.total_out!=8192 || std::memcmp(result.data()+2,expected->data()+2,8190)){
            deflateEnd(&s);return {};
        }
        s.avail_out=uInt(result.size()-s.total_out);
    }
    // Keep all input and Z_FINISH exactly as before. Drain the output in
    // bounded chunks to report real work, even on a single very large PNG.
    // Stored blocks (level 0) can depend on the size of the output buffer.
    const auto chunk=std::max<size_t>(32768,(n+127)/128);
    int rc;
    do {
        const size_t before=s.total_out;
        const size_t left=result.size()-before;
        s.avail_out=uInt(cfg.level?std::min(left,chunk):left);
        rc=deflate(&s,Z_FINISH);
        // A candidate may match the first block but diverge later. Compare
        // the newly drained bytes before reporting the matched prefix.
        if(expected && before>=8192 && (s.total_out>n ||
           std::memcmp(result.data()+before,expected->data()+before,s.total_out-before))){
            deflateEnd(&s);return {};
        }
        reportCodecProgress("还原 PNG",double(s.total_out)/n);
    }while(rc==Z_OK && !s.avail_out && s.total_out<result.size());
    const auto size = s.total_out;
    deflateEnd(&s);
    if (rc!=Z_STREAM_END || size!=n) return {};
    // libpng may lower CINFO when the entire image fits a smaller window.
    if (cmf!=result[0] || flg!=result[1]) {
        check(raw.size() <= (1u << (8+(cmf>>4))));
        result[0]=cmf;
        result[1]=flg;
    }
    result.resize(n);
    return result;
}
Bytes pngRestore(const Picture& p, const Bytes& recipe, const Bytes* provenRaw=nullptr,
                 const Bytes* provenStream=nullptr) {
    Reader r{recipe,head};
    const auto* spec = r.take(3);
    check(spec[0]==2 || spec[0]==6);
    const size_t n = r.number(), pre = r.number();
    check(n>0 && n<=65536);
    const auto* lengths = r.take(n*4);
    const auto* filters = r.take(p.h);
    // Version A1 has an extra length-prefixed zlib stream after the filter
    // bytes. P1 keeps its original layout, including opaque RGBA files.
    Bytes alpha;
    if (recipe[0]=='A') {
        check(spec[0]==6);
        const uint32_t compressed = r.number();
        const uint8_t* data = r.take(compressed);
        alpha.resize(size_t(p.w)*p.h);
        uLongf dst=alpha.size();
        uLong src=compressed;
        check(uncompress2(alpha.data(),&dst,data,&src)==Z_OK &&
              dst==alpha.size() && src==compressed);
    }
    const size_t meta = r.left();
    check(meta<=maxMeta && pre<=meta);
    const auto* extra = r.take(meta);
    pngExtras(extra,pre);
    pngExtras(extra+pre,meta-pre);
    uint64_t bytes = 0;
    for (size_t i=0; i<n; ++i) bytes += le(lengths+4*i);
    const size_t fileSize = le(recipe.data()+3);
    check(45+meta+12*n+bytes == fileSize);
    // On identification the full IDAT was just reproduced by this very
    // profile. Verify the inverse filter as well, then reuse those exact
    // bytes to check the container. Readers always regenerate the stream.
    auto filtered = pngFilter(p,filters,spec[0]==2 ? 3 : 4,alpha,provenRaw);
    Bytes generated;
    if(provenRaw)check(provenStream);
    else generated=deflateRows(filtered,recipe[2],size_t(bytes),spec[1],spec[2],
                               size_t(p.w)*(spec[0]==2?3:4)+1);
    const auto& stream=provenRaw?*provenStream:generated;
    check(stream.size()==bytes && bytes>0);
    Bytes out(signature,signature+8), ihdr;
    out.reserve(fileSize);
    putBE(ihdr,p.w);
    putBE(ihdr,p.h);
    ihdr.insert(ihdr.end(),{8,spec[0],0,0,0});
    pngChunk(out,"IHDR",ihdr.data(),ihdr.size());
    out.insert(out.end(),extra,extra+pre);
    size_t pos=0;
    for (size_t i=0; i<n; ++i) {
        const size_t length=le(lengths+4*i);
        pngChunk(out,"IDAT",stream.data()+pos,length);
        pos += length;
    }
    out.insert(out.end(),extra+pre,extra+meta);
    pngChunk(out,"IEND",nullptr,0);
    return out;
}
bool pngIdentify(const Bytes& file, Picture& p, Bytes& recipe, Bytes* decodedRgba) {
    const auto* src=file.data();
    if (file.size()<63 || pngPart(src+8,file.size()-8)!=25 || !tag(src+12,"IHDR"))
        return false;
    p.w=be(src+16);
    p.h=be(src+20);
    const auto type=src[25];
    if (!sizeOK(p.w,p.h) || src[24]!=8 || (type!=2 && type!=6) ||
        src[26] || src[27] || src[28]) return false;
    const unsigned channels=type==2 ? 3 : 4;
    const size_t rawSize=(size_t(p.w)*channels+1)*p.h;
    size_t pos=33, end=file.size()-12;
    check(pngPart(src+end,12)==12 && tag(src+end+4,"IEND"));
    size_t first=0, last=0;
    Bytes stream,lengths;
    while (pos<end) {
        const size_t n=pngPart(src+pos,end-pos);
        if (tag(src+pos+4,"IDAT")) {
            if (!first) first=pos;
            else check(last==pos);
            check(lengths.size()<65536*4 && stream.size()+n-12<=compressBound(rawSize)+1024);
            put(lengths,uint32_t(n-12));
            stream.insert(stream.end(),src+pos+8,src+pos+n-4);
            last=pos+n;
        }
        pos += n;
    }
    check(first && stream.size()>=6 && first-33+end-last<=maxMeta);
    pngExtras(src+33,first-33);
    pngExtras(src+last,end-last);
    Bytes alpha;
    if(decodedRgba){
        // Reuse the already validated, unassociated libpng samples. Release
        // the RGBA canvas before allocating the inflated IDAT. pngRestore
        // still checks every filtered byte and the complete source file.
        const size_t pixels=size_t(p.w)*p.h;
        check(decodedRgba->size()==4*pixels);
        p.rgb.resize(3*pixels);
        if(channels==4)alpha.resize(pixels);
        for(size_t i=0;i<pixels;i++){
            std::memcpy(p.rgb.data()+3*i,decodedRgba->data()+4*i,3);
            if(channels==4)alpha[i]=(*decodedRgba)[4*i+3];
        }
        Bytes().swap(*decodedRgba);
    }
    reportCodecProgress("展开 PNG 数据",.02);
    Bytes raw(rawSize);
    uLongf out = raw.size();
    uLong in = stream.size();
    if (uncompress2(raw.data(),&out,stream.data(),&in)!=Z_OK ||
        out!=raw.size() || in!=stream.size()) return false;

    recipe=header('P',0,file);
    recipe.insert(recipe.end(),{type,stream[0],stream[1]});
    put(recipe,uint32_t(lengths.size()/4));
    put(recipe,uint32_t(first-33));
    recipe.insert(recipe.end(),lengths.begin(),lengths.end());
    reportCodecProgress("读取 PNG 滤波行",.10);
    if(decodedRgba){
        const size_t stride=size_t(p.w)*channels+1;
        for(size_t y=0;y<p.h;y++){
            check(raw[y*stride]<=4);
            recipe.push_back(raw[y*stride]);
        }
    }else pngPixels(raw,p,recipe,channels,alpha);
    if (std::any_of(alpha.begin(),alpha.end(),[](uint8_t v){ return v!=255; })) {
        // Reserve room for the original ancillary chunks. Never retain a
        // partial recipe if the compressed alpha exceeds the archive limit.
        constexpr size_t limit=5u*1024*1024;
        const size_t used=recipe.size()+4+(first-33)+(end-last);
        if (used>=limit) return false;
        uLongf bytes=std::min<size_t>(compressBound(alpha.size()),limit-used);
        Bytes compressed(bytes);
        if (compress2(compressed.data(),&bytes,alpha.data(),alpha.size(),6)!=Z_OK) return false;
        recipe[0]='A';
        put(recipe,uint32_t(bytes));
        recipe.insert(recipe.end(),compressed.begin(),compressed.begin()+bytes);
    }
    Bytes().swap(alpha);
    recipe.insert(recipe.end(),src+33,src+first);
    recipe.insert(recipe.end(),src+last,src+end);
    unsigned fl=stream[1]>>6;
    static std::atomic<unsigned> hints[4]{};
    unsigned hint=hints[fl].load(std::memory_order_relaxed);
    // Try the last exact match first, then likely profiles, then *all*
    // remaining compatible profiles. Never fall back after just three tries.
    std::vector<unsigned> order;
    auto offer=[&](unsigned id) {
        if(unsigned(profiles[id].flevel)==fl &&
           std::find(order.begin(),order.end(),id)==order.end())order.push_back(id);
    };
    if(hint)offer(hint);
    if(lengths.size()>=4&&le(lengths.data())==65536){
        if(fl==0){offer(28);offer(29);offer(19);}
        if(fl==2){offer(15);offer(20);}
        if(fl==3){offer(17);offer(21);}
    }
    for(unsigned id=0;id<count;id++)offer(id);
    for(unsigned i=0;i<order.size();++i){
        const auto id=order[i];
        {
            // A successful preset accounts for all the remaining IDAT
            // bytes, however many other presets were available.
            const double start=.18+.75*i/order.size();
            CodecProgress attempt("核对 PNG",i,unsigned(order.size()),start,.93-start);
            if(deflateRows(raw,id,stream.size(),stream[0],stream[1],size_t(p.w)*channels+1,&stream)!=stream) continue;
        }
        reportCodecProgress("验证 PNG 原件",.95);
        recipe[2]=uint8_t(id);
        if (pngRestore(p,recipe,&raw,&stream)!=file) return false;
        hints[fl].store(id,std::memory_order_relaxed);
        return true;
    }
    return false;
}

}

Bytes restore(const Picture& p, const Bytes& recipe) {
    check(sizeOK(p.w,p.h) && p.rgb.size() == size_t(p.w)*p.h*3);
    check(recipe.size() >= head && recipe.size() <= maxMeta+1024*1024 &&
          recipe[1] == 1 && le(recipe.data()+3) <= maxFile);
    Bytes result;
    if (recipe[0] == 'W') result = webRestore(p,recipe);
    else if (recipe[0] == 'P' || recipe[0] == 'A') result = pngRestore(p,recipe);
    else throw std::runtime_error("Unknown picture recipe");
    if (result.size() != le(recipe.data()+3) || crc(result.data(),result.size()) != le(recipe.data()+7))
        throw std::runtime_error("Reconstructed file mismatch. Check image codec version.");
    return result;
}

bool identify(const Bytes& file, Picture& p, Bytes& recipe, std::chrono::steady_clock::time_point until,
              Bytes* decodedRgba) {
    p = {};
    recipe.clear();
    if (file.size() < 12 || file.size() > maxFile) return false;
    try {
        if (tag(file.data(),"RIFF") && webIdentify(file,p,recipe,until)) return true;
        if (!std::memcmp(file.data(),signature,8) && pngIdentify(file,p,recipe,decodedRgba)) return true;
    } catch (const std::runtime_error&) { /* Use the ordinary byte stream. */ }
    p = {};
    recipe.clear();
    return false;
}
}
