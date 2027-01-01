#include "gsc_source.hpp"
#include "gpb1.hpp"
#include "png.hpp"
#include "bmp_layout.hpp"
#include "../../../common/image_limits.hpp"
#include "../../../archive/container/archive_hash.hpp"
#include <zlib.h>

namespace mica::gsc::source {
namespace {
using std::vector;
constexpr U gpb=0x31425047u;
U big(const Byte* p){return U(p[0])<<24|U(p[1])<<16|U(p[2])<<8|p[3];}
Header describe(const Bytes& input) {
    if(bmp::signature(input.data(),input.size())){
        const auto b=bmp::Layout::read(input.data(),input.size());
        Header h;h.sourceMarker=bmpMarker;h.original=U(input.size());
        h.width=b.width;h.height=b.height;h.format=b.channels|(b.topDown?256u:0u);h.rows=b.raster;
        h.digest=shp::sha(input.data(),input.size());return h;
    }
    const png::File f(input);
    const Wide rows=Wide(f.row(f.width)+1)*f.height;
    check(rows&&rows<=maxOriginal,"GSC PNG source raster exceeds 512 MiB");
    Header h;
    h.original=U(input.size());h.width=f.width;h.height=f.height;
    h.format=f.depth|(f.type<<8)|(f.adam<<16);h.rows=U(rows);
    // Check structure and every chunk checksum even if the exact writer
    // cannot benefit from replay and stores the source bytes instead.
    for(const auto& c:f.chunks){
        const auto* p=input.data()+c.offset;
        check(U(crc32(0,p,c.size+4))==big(p+c.size+4),"Invalid PNG chunk CRC");
    }
    h.digest=shp::sha(input.data(),input.size());
    return h;
}
void validate(const Header& expected,const Bytes& actual) {
    check(actual.size()==expected.original,"GSC original length mismatch");
    const auto h=describe(actual);
    check(h.sourceMarker==expected.sourceMarker&&h.digest==expected.digest&&h.width==expected.width&&h.height==expected.height&&
          h.format==expected.format&&h.rows==expected.rows,"GSC original SHA-256 or geometry mismatch");
}
Bytes encodeBmp(Codec& codec,PngBatches& batches,const Bytes& input,Header h,const bmp::Layout& b,bool fast) {
    // Existing tiled and other image modes are reversible over stored
    // channels, including the row padding and fourth byte of BI_RGB.
    if(shlimit::fits(b.width,b.height)){
        try {
            batches.makeRoom(b.raster);
            const auto raster=codec.encodeImage(input.data()+b.offset,b.width,b.height,b.channels,b.stride,
                fast?Preset::fast:Preset::normal).copy();
            if(raster.size()+headerBytes+8<b.raster){
                const auto restored=codec.decode(raster.data(),raster.size());
                check(restored.size()==b.raster&&std::memcmp(restored.data(),input.data()+b.offset,b.raster)==0,
                      "GSC BMP raster readback changed source bytes");
                Bytes payload(8);put(payload.data(),b.offset);put(payload.data()+4,U(raster.size()));
                payload.insert(payload.end(),input.begin(),input.begin()+b.offset);
                payload.insert(payload.end(),raster.begin(),raster.end());
                payload.insert(payload.end(),input.begin()+b.offset+b.raster,input.end());
                h.method=bmpRaster;h.payload=U(payload.size());return h.write(payload);
            }
        } catch(const BudgetError&) {
            codec.releaseScratch();
        }
    }
    return {};
}
View bmpFrame(const Byte* p,const Header& h) {
    check(h.payload>=8,"Invalid GSC BMP replay lengths");
    const size_t prefix=word(p),frame=word(p+4);
    check(prefix>=54&&prefix<=h.payload-8&&frame<=h.payload-8-prefix,
          "Invalid GSC BMP replay bounds");
    const size_t suffix=h.payload-8-prefix-frame;
    check(prefix+h.rows+suffix==h.original,"Invalid GSC BMP original length");
    const auto* raster=p+8+prefix;
    const auto f=Frame::read(raster,frame);
    const U channels=h.format&0xffu;
    check(f.mode!=Frame::bytes&&f.width==h.width&&f.height==h.height&&f.channels==channels&&
          f.stride==((h.width*channels+3)&~U(3))&&f.size==h.rows,"Invalid GSC BMP raster geometry");
    return {raster,frame};
}
Bytes decodeBmp(Codec& codec,PngBatches& batches,const Byte* p,const Header& h) {
    const auto [raster,frame] = bmpFrame(p,h);
    const size_t prefix=word(p),suffix=h.payload-8-prefix-frame;
    batches.makeRoom(h.rows);
    Bytes decoded;
    try{decoded=codec.decode(raster,frame);}
    catch(const BudgetError&){
        batches.makeRoom(codec.limit());
        decoded=codec.decode(raster,frame);
    }
    check(decoded.size()==h.rows,"Invalid GSC BMP decoded length");
    Bytes out;out.reserve(h.original);out.insert(out.end(),p+8,p+8+prefix);
    out.insert(out.end(),decoded.begin(),decoded.end());out.insert(out.end(),raster+frame,raster+frame+suffix);
    validate(h,out);return out;
}
Bytes member(const Byte* p,U n) {
    Bytes out(12+size_t(n));put(out.data(),gpb);put(out.data()+4,1);put(out.data()+8,n);
    std::memcpy(out.data()+12,p,n);return out;
}
}

void validateOriginal(const Header& expected, const Bytes& original) {
    validate(expected, original);
}

Preview previewBmp(Codec& codec, const Bytes& stream, U original,
                   const std::array<Byte,32>& digest, const ReadOptions& options) {
    options.checkpoint();
    const auto h=Header::read(stream.data(),stream.size(),stream.size());
    check(h.sourceMarker==bmpMarker && h.method==bmpRaster && h.original==original &&
          h.digest==digest, "Invalid GSC BMP preview header");
    const auto* p=stream.data()+headerBytes;
    const auto frame=bmpFrame(p,h);
    const auto b=bmp::Layout::readHeader(p+8,word(p),h.original);
    check(b.width==h.width && b.height==h.height && b.offset==word(p) &&
          (b.channels|(b.topDown?256u:0u))==h.format,"Invalid GSC BMP shell");
    const U stride=b.width*3;
    options.requireBytes(Wide(stride)*b.height);
    const auto raster=codec.decodeImage(frame.data,frame.size);
    check(raster.size==b.raster, "Invalid BMP preview length");
    options.checkpoint();
    Preview image{Bytes(stride*b.height),b.width,b.height,3,stride,false};
    // BI_RGB stores BGR or BGRX, with up to three padding bytes per row.
    for (U y=0; y<b.height; ++y) {
        if (!(y%128)) options.checkpoint();
        auto src=raster.data+(b.topDown?y:b.height-1-y)*b.stride;
        auto dst=image.data.data()+y*stride;
        for (U x=0; x<b.width; ++x,src+=b.channels,dst+=3) {
            dst[0]=src[2]; dst[1]=src[1]; dst[2]=src[0];
        }
    }
    options.checkpoint();
    return image;
}

Bytes tryBmpRecipe(Codec& codec,PngBatches& scratch,const Bytes& input,bool fast){
    bmp::Layout b{};
    try{b=bmp::Layout::read(input.data(),input.size());}
    catch(const Error&){return {};}
    return encodeBmp(codec,scratch,input,describe(input),b,fast);
}
Bytes storeBmpSource(const Bytes& input){
    auto h=describe(input);
    check(h.sourceMarker==bmpMarker,"BMP input changed during packing");
    h.method=raw;h.payload=h.original;return h.write(input);
}
Bytes restoreStoredBmpSource(const Bytes& stream,U original,const std::array<Byte,32>& digest){
    const auto h=Header::read(stream.data(),stream.size(),stream.size());
    check(h.sourceMarker==bmpMarker&&h.method==raw&&h.original==original&&h.digest==digest,
          "Invalid stored BMP1 source header");
    Bytes result(stream.begin()+headerBytes,stream.end());validate(h,result);return result;
}
Bytes restoreBmpSource(Codec& codec,PngBatches& scratch,const Bytes& stream,U original,
                       const std::array<Byte,32>& digest){
    const auto h=Header::read(stream.data(),stream.size(),stream.size());
    check(h.sourceMarker==bmpMarker&&h.original==original&&h.digest==digest,
          "Invalid GSA1 BMP source header");
    if(h.method==raw)return restoreStoredBmpSource(stream,original,digest);
    check(h.method==bmpRaster&&stream.size()<original,"Invalid GSA1 BMP recipe");
    return decodeBmp(codec,scratch,stream.data()+headerBytes,h);
}

Session::Session(Codec& frames,bool quick):codec(frames),fast(quick),batches(new PngBatches(frames,quick)){}
Session::~Session()=default;
void Session::release(){batches->makeRoom(codec.limit());}
Bytes Session::encodeTiff(const Bytes& input,const TiffPrepared& prepared){
    return tryTiffRaster(codec,*batches,input,prepared,fast);
}
Bytes Session::decodeTiff(const Bytes& stream,const TiffReplay& plan){
    return restoreTiffRecipe(codec,*batches,stream,plan);
}

vector<Bytes> Session::encode(const vector<Bytes>& input) {
    check(!input.empty()&&input.size()<=512,"Invalid GSC source batch count");
    vector<Header> headers;
    vector<U> sizes;
    Wide total=0;
    for(const auto& file:input){
        auto h=describe(file);sizes.push_back(h.original);total+=h.original;
        headers.push_back(h);
    }
    check(input.size()==1||total<=maxBatch,"GSC source batch exceeds 32 MiB");
    // Encode all eligible PNG originals together, then split the GPB1
    // directory into independent one-member packets. Verify the combined
    // reconstructed originals before publishing any of the records.
    // Bitmap records are solitary in the CLI; retain the existing PNG batching path.
    if(headers.front().sourceMarker==bmpMarker){
        check(input.size()==1,"BMP source encoding requires a solitary group");
        const auto& file=input.front();auto h=headers.front();
        auto encoded=encodeBmp(codec,*batches,file,h,bmp::Layout::read(file.data(),file.size()),fast);
        if(encoded.empty()){h.method=raw;h.payload=h.original;encoded=h.write(file);}
        vector<Bytes> result;result.push_back(std::move(encoded));return result;
    }
    for(const auto& h:headers)check(h.sourceMarker==marker,"Mixed BMP/PNG encode group");
    Bytes gpbPacket;
    vector<U> lengths(input.size(),0);
    bool replay=total<=maxBatch&&batches->encode(input,gpbPacket);
    if(replay){
        lengths=pngBatchLengths(gpbPacket.data(),gpbPacket.size(),gpbPacket.size(),sizes);
        auto restored=batches->decode(gpbPacket,sizes);
        check(restored==input,"GSC PNG source replay changed original bytes");
    }
    size_t at=8+4*input.size();
    vector<Bytes> result;result.reserve(input.size());
    for(size_t i=0;i<input.size();++i){
        auto h=headers[i];Bytes payload;
        if(replay&&lengths[i]&&size_t(lengths[i])+12+headerBytes<h.original){
            payload=member(gpbPacket.data()+at,lengths[i]);h.method=recipe;
        }
        if(replay)at+=lengths[i]?lengths[i]:h.original;
        // The GSA writer also falls back to ordinary GPU bytes for images
        // not worth exact PNG replay. Never inflate an incompressible input.
        if(payload.empty()&&!fast&&h.original<=(64u<<20)){
            try {
                batches->makeRoom(h.original);
                auto compressed=codec.encodeBytes(input[i].data(),input[i].size());
                if(compressed.size()+headerBytes<h.original){
                    check(codec.decode(compressed.data(),compressed.size())==input[i],
                          "GSC source byte readback changed original PNG");
                    payload=std::move(compressed);h.method=bytes;
                }
            } catch(const BudgetError&) {
                // A raw source is still exact; only a device allocation
                // failure may select this fallback, never a failed check.
                codec.releaseScratch();
            }
        }
        if(payload.empty()){h.method=raw;h.payload=h.original;result.push_back(h.write(input[i]));}
        else {h.payload=U(payload.size());result.push_back(h.write(payload));}
    }
    return result;
}

vector<Bytes> Session::decode(const vector<Bytes>& streams) {
    check(!streams.empty()&&streams.size()<=512,"Invalid GSC source batch count");
    vector<Header> headers;vector<Bytes> result(streams.size());
    Wide sum=0;
    for(const auto& frame:streams){
        auto h=Header::read(frame.data(),frame.size(),frame.size());
        sum+=h.original;headers.push_back(h);
    }
    check(streams.size()==1||sum<=maxBatch,"GSC source decode batch exceeds 32 MiB");
    // Gather independent recipe members into bounded GPU replay groups.
    vector<size_t> replayIndices;
    for(size_t i=0;i<streams.size();++i){
        const auto& h=headers[i];const auto* p=streams[i].data()+headerBytes;
        if(h.method==raw){
            result[i].assign(p,p+h.payload);validate(h,result[i]);
        }else if(h.method==bytes){
            auto f=Frame::read(p,h.payload);
            check(f.mode==Frame::bytes&&f.size==h.original,"Invalid GSC original byte frame");
            batches->makeRoom(h.original);
            try {result[i]=codec.decode(p,h.payload);}
            catch(const BudgetError&){
                batches->makeRoom(codec.limit());
                result[i]=codec.decode(p,h.payload);
            }
            validate(h,result[i]);
        }else if(h.method==bmpRaster){
            result[i]=decodeBmp(codec,*batches,p,h);
        }else{
            check(h.sourceMarker==marker&&h.method==recipe,"Source recipe requires its dedicated decoder");
            replayIndices.push_back(i);
        }
    }
    size_t first=0;
    while(first<replayIndices.size()){
        vector<U> expected,lengths;size_t last=first;
        Wide rows=0,original=0;
        while(last<replayIndices.size()){
            const auto i=replayIndices[last];
            const auto& r=headers[i];
            if(last!=first&&(rows+r.rows>maxRows||original+r.original>maxBatch))break;
            const auto* q=streams[i].data()+headerBytes;
            const auto one=pngBatchLengths(q,r.payload,r.payload,{r.original});
            check(one.size()==1&&one[0],"Invalid GSC original PNG recipe member");
            expected.push_back(r.original);lengths.push_back(one[0]);
            rows+=r.rows;original+=r.original;++last;
        }
        check(!expected.empty()&&rows<=maxRows&&original<=maxBatch,"GSC source recipe exceeds batch limits");
        Bytes joined(8+lengths.size()*4);
        put(joined.data(),gpb);put(joined.data()+4,U(lengths.size()));
        for(size_t k=0;k<lengths.size();++k){
            put(joined.data()+8+k*4,lengths[k]);
            const auto* q=streams[replayIndices[first+k]].data()+headerBytes+12;
            joined.insert(joined.end(),q,q+lengths[k]);
        }
        auto restored=batches->decode(joined,expected);
        check(restored.size()==expected.size(),"Invalid GSC PNG replay count");
        for(size_t k=0;k<restored.size();++k){
            const auto i=replayIndices[first+k];
            result[i]=std::move(restored[k]);validate(headers[i],result[i]);
        }
        first=last;
    }
    return result;
}
}
