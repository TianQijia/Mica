#include "gsc_common_source.hpp"
#include "../../../archive/formats/jpeg_exact.hpp"
#include "../../../archive/container/archive_hash.hpp"

namespace mica::gsc::source {
namespace {
Header describeCommon(const Bytes& input,const OriginalDigest* digest=nullptr){
    const auto kind=image_source::detect(input.data(),input.size());
    check(kind!=image_source::unknown&&input.size()<=maxOriginal,"Unrecognized or oversized image source");
    Header h;h.sourceMarker=imageMarker;h.format=kind;h.original=U(input.size());
    h.digest=digest?*digest:shp::sha(input.data(),input.size());return h;
}
Bytes jpegRecord(const Bytes& input,Header h){
    if(h.format!=image_source::jpeg)return {};
    Bytes replay;
    // JER1 uses original entropy choices and original header, and legacy
    // packJpeg already mandates byte-identical replay. Never duplicate the
    // original or choose a recipe with no net archive savings.
    if(!shp::packJpeg(input,replay)||replay.size()+headerBytes>=input.size())return {};
    h.method=jpegCpu;h.payload=U(replay.size());return h.write(replay);
}
}
Bytes encodeCommonImage(const Bytes& input,bool fast){
    if(image_source::detect(input.data(),input.size())==image_source::unknown)return {};
    check(input.size()<=maxOriginal,"Oversized image source");
    return encodeCommonImage(input,fast,shp::sha(input.data(),input.size()));
}
Bytes encodeCommonImage(const Bytes& input,bool fast,const OriginalDigest& digest){
    auto h=describeCommon(input,&digest);
    if(!fast){
        auto record=jpegRecord(input,h);
        if(!record.empty())return record;
    }
    h.method=raw;h.payload=h.original;return h.write(input);
}
Bytes tryJpegRecipe(const Bytes& input,const OriginalDigest* digest){
    if(image_source::detect(input.data(),input.size())!=image_source::jpeg)return {};
    return jpegRecord(input,describeCommon(input,digest));
}
Bytes decodeCommonImage(const Bytes& stream){
    const auto h=Header::read(stream.data(),stream.size(),stream.size());
    return decodeCommonPayload(h,Bytes(stream.begin()+headerBytes,stream.end()),{});
}
Bytes decodeCommonPayload(const Header& h,Bytes payload,const ReadOptions& task){
    check(h.sourceMarker==imageMarker && payload.size()==h.payload,"Invalid common-image payload");
    Bytes restored;
    if(h.method==jpegCpu){
        check(headerBytes+payload.size()<h.original,"Unprofitable CPU JPEG recipe");
        restored=task.tracked(Backend::cpu,Phase::decoding,h.payload,[&]{
            return shp::unpackJpeg(payload,h.original);
        });
    }else{
        check(h.method==raw,"Invalid common-image source method");
        restored=std::move(payload);
    }
    task.tracked(Backend::cpu,Phase::verifying,restored.size(),[&]{
        const auto got=describeCommon(restored);
        check(got.original==h.original&&got.format==h.format&&got.digest==h.digest,
              "Common image source type, length or SHA-256 mismatch");
    });
    return restored;
}
Bytes restoreJpegRecipe(const Bytes& stream,U original,const std::array<Byte,32>& digest){
    const auto h=Header::read(stream.data(),stream.size(),stream.size());
    check(h.sourceMarker==imageMarker&&h.method==jpegCpu&&h.format==image_source::jpeg&&
          h.original==original&&h.digest==digest,"Invalid GSA1 JPEG source header");
    return decodeCommonImage(stream);
}
}
