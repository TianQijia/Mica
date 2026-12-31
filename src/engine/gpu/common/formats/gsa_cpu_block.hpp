#pragma once
#include "../runtime/types.hpp"
#include "image_source_types.hpp"
#include <memory>
#include <zstd.h>

// New GSA ordinary-file records. Legacy kind 0 is a GPU byte frame and
// remains readable; kind 4 is reserved for native TIFF image reconstruction.
namespace mica::gsc::cpu_block {
constexpr U zstd=5,store=6;
constexpr U cap=32u<<20;
inline bool compressedSource(const Byte* p,size_t n){
    const auto type=image_source::detect(p,n);
    if(type!=image_source::unknown&&type!=image_source::tiff)return true;
    using image_source::equal;
    if(equal(p,n,4,"ftyp",4)&&n>=16){
        const U length=image_source::big(p);
        if(length>=16&&length%4==0){
            const size_t end=std::min({size_t(length),n,size_t(256)});
            for(size_t at=8;at+4<=end;at+=4){
                if(at==12)continue;
                if(equal(p,n,at,"qt  ",4)||equal(p,n,at,"isom",4)||equal(p,n,at,"iso",3)||
                   equal(p,n,at,"mp41",4)||equal(p,n,at,"mp42",4)||equal(p,n,at,"avc1",4)||
                   equal(p,n,at,"M4A ",4)||equal(p,n,at,"M4V ",4)||equal(p,n,at,"3gp",3)||
                   equal(p,n,at,"dash",4))return true;
            }
        }
    }
    // Recognizable compressed audio framing. Do not classify arbitrary
    // .mp3/.ogg extensions as media without their actual signature.
    if(equal(p,n,0,"ID3",3)&&n>=10&&p[3]>=2&&p[3]<=4&&
       !(p[6]&128)&&!(p[7]&128)&&!(p[8]&128)&&!(p[9]&128))return true;
    if(n>=4&&p[0]==0xff&&(p[1]&0xe0)==0xe0&&(p[1]&0x18)!=0x08&&
       (p[1]&6)!=0&&(p[2]&0xf0)!=0xf0&&(p[2]&0x0c)!=0x0c)return true;
    return equal(p,n,0,"\x89PNG\r\n\x1a\n",8)||
           equal(p,n,0,"PK\x03\x04",4)||equal(p,n,0,"PK\x05\x06",4)||
           equal(p,n,0,"PK\x07\x08",4)||equal(p,n,0,"\x1f\x8b",2)||
           equal(p,n,0,"\xfd" "7zXZ\0",6)||equal(p,n,0,"7z\xbc\xaf\x27\x1c",6)||
           equal(p,n,0,"Rar!\x1a\x07",6)||equal(p,n,0,"BZh",3)||
           equal(p,n,0,"\x28\xb5\x2f\xfd",4)||
           equal(p,n,0,"fLaC",4)||equal(p,n,0,"OggS",4)||
           equal(p,n,0,"GSA1\r\n\x1a\n",8)||equal(p,n,0,"GSC1",4);
}
struct Block {U kind;Bytes payload;};
inline Block encode(Bytes input,bool forceStore,bool fast){
    check(!input.empty()&&input.size()<=cap,"Invalid GSA1 CPU input block");
    if(forceStore||input.size()<128)return {store,std::move(input)};
    Bytes compressed(ZSTD_compressBound(input.size()));
    const size_t len=ZSTD_compress(compressed.data(),compressed.size(),input.data(),input.size(),fast?1:3);
    check(!ZSTD_isError(len),"GSA1 Zstd compression failed");
    // Avoid ineffective compression. At least 1% and 64 bytes saved.
    const size_t minGain=std::max(size_t(64),(input.size()+99)/100);
    if(len>=input.size()||input.size()-len<minGain)return {store,std::move(input)};
    compressed.resize(len);return {zstd,std::move(compressed)};
}
inline Bytes decode(Bytes payload,U kind,U original){
    check(original&&original<=cap&&!payload.empty(),"Invalid GSA1 CPU block size");
    if(kind==store){
        check(payload.size()==original,"Invalid GSA1 stored block size");
        return payload;
    }
    check(kind==zstd&&payload.size()<original,"Invalid GSA1 Zstd block size");
    check(ZSTD_getFrameContentSize(payload.data(),payload.size())==original,
          "Invalid GSA1 Zstd frame content size");
    const auto frameSize=ZSTD_findFrameCompressedSize(payload.data(),payload.size());
    check(!ZSTD_isError(frameSize)&&frameSize==payload.size(),"Invalid GSA1 Zstd frame boundary");
    std::unique_ptr<ZSTD_DCtx,decltype(&ZSTD_freeDCtx)> ctx(ZSTD_createDCtx(),ZSTD_freeDCtx);
    check(bool(ctx),"Cannot create GSA1 Zstd decoder");
    check(!ZSTD_isError(ZSTD_DCtx_setParameter(ctx.get(),ZSTD_d_windowLogMax,25)),
          "Cannot bound GSA1 Zstd decoder window");
    Bytes result(original);
    const size_t size=ZSTD_decompressDCtx(ctx.get(),result.data(),result.size(),payload.data(),payload.size());
    check(!ZSTD_isError(size)&&size==original,"Invalid GSA1 Zstd decoded length");
    return result;
}
}
