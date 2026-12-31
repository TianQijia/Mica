#include "gsc_source.hpp"
#include "gpb1.hpp"
#include "png.hpp"
#include "../../../archive/container/archive_hash.hpp"
#include <zlib.h>

namespace mica::gsc::source {
namespace {
using std::vector;
constexpr U gpb=0x31425047u;
U big(const Byte* p){return U(p[0])<<24|U(p[1])<<16|U(p[2])<<8|p[3];}
Header describe(const Bytes& input) {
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
    check(actual.size()==expected.original,"GSC PNG original length mismatch");
    const auto h=describe(actual);
    check(h.digest==expected.digest&&h.width==expected.width&&h.height==expected.height&&
          h.format==expected.format&&h.rows==expected.rows,"GSC PNG original SHA-256 or geometry mismatch");
}
Bytes member(const Byte* p,U n) {
    Bytes out(12+size_t(n));put(out.data(),gpb);put(out.data()+4,1);put(out.data()+8,n);
    std::memcpy(out.data()+12,p,n);return out;
}
}

Session::Session(Codec& frames,bool quick):codec(frames),fast(quick),batches(new PngBatches(frames,quick)){}
Session::~Session()=default;
void Session::release(){batches->makeRoom(codec.context().limit);}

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
#ifdef MICA_METAL
                codec.device().discard();
#endif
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
                batches->makeRoom(codec.context().limit);
                result[i]=codec.decode(p,h.payload);
            }
            validate(h,result[i]);
        }else replayIndices.push_back(i);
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
