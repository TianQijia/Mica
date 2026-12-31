#include "recipe.hpp"
#include "../../common/codec_progress.hpp"
#include <zlib.h>
#include <algorithm>
#include <atomic>
#include <cstdlib>

namespace shp::recipes {
namespace {
// PNG: store row filter choices, split positions, codec profile and non-image
// chunks. The filtered stream and every IDAT are regenerated from RGB.
constexpr uint8_t signature[] = {137,80,78,71,13,10,26,10};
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
Bytes rebuildPng(const Picture& p, const Bytes& recipe, const Bytes* provenRaw,
                 const Bytes* provenStream) {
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
} // namespace

Bytes pngRestore(const Picture& p, const Bytes& recipe) {
    return rebuildPng(p,recipe,nullptr,nullptr);
}

bool pngIdentify(const Bytes& file, Picture& p, Bytes& recipe, Bytes* decodedRgba) {
    const auto* src=file.data();
    if (file.size()<63 || std::memcmp(src,signature,8) || pngPart(src+8,file.size()-8)!=25 || !tag(src+12,"IHDR"))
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
        // the RGBA canvas before allocating the inflated IDAT. rebuildPng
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
            // Several presets can match almost the entire IDAT prefix.
            // Give each its own interval until we prove an exact match.
            CodecProgress attempt("核对 PNG",i,unsigned(order.size()),.18,.75);
            if(deflateRows(raw,id,stream.size(),stream[0],stream[1],size_t(p.w)*channels+1,&stream)!=stream) continue;
        }
        reportCodecProgress("验证 PNG 原件",.95);
        recipe[2]=uint8_t(id);
        if (rebuildPng(p,recipe,&raw,&stream)!=file) return false;
        hints[fl].store(id,std::memory_order_relaxed);
        return true;
    }
    return false;
}
} // namespace shp::recipes
