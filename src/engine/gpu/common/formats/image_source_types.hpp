#pragma once
#include "../runtime/types.hpp"

// A source type identifies a recognizable container, not successful image
// rendering or decoded pixels. Never invoke an opaque format's parser merely
// to preserve a file. ISO BMFF detection is limited to bounded ftyp data.
namespace mica::gsc::image_source {
enum Kind:U { unknown=0,jpeg=1,webp=2,tiff=3,gif=4,avif=5,heic=6,heif=7,jxl=8 };
inline bool equal(const Byte* p,size_t n,size_t at,const char* literal,size_t len){
    return p&&at<=n&&len<=n-at&&std::memcmp(p+at,literal,len)==0;
}
inline U big(const Byte* p){return U(p[0])<<24|U(p[1])<<16|U(p[2])<<8|U(p[3]);}
inline Kind detect(const Byte* p,size_t n){
    if(!p)return unknown;
    if(n>=3&&p[0]==0xff&&p[1]==0xd8&&p[2]==0xff)return jpeg;
    if(equal(p,n,0,"RIFF",4)&&equal(p,n,8,"WEBP",4))return webp;
    if(equal(p,n,0,"II\x2a\0",4)||equal(p,n,0,"MM\0\x2a",4)||
       equal(p,n,0,"II\x2b\0",4)||equal(p,n,0,"MM\0\x2b",4))return tiff;
    if(equal(p,n,0,"GIF87a",6)||equal(p,n,0,"GIF89a",6))return gif;
    if((n>=2&&p[0]==0xff&&p[1]==0x0a)||
       equal(p,n,0,"\0\0\0\x0cJXL \x0d\x0a\x87\x0a",12))return jxl;
    if(!equal(p,n,4,"ftyp",4)||n<16)return unknown;
    const U length=big(p);
    // Ordinary, explicitly sized file-type boxes only. Never walk arbitrary
    // offsets or allocate based on an untrusted container declaration.
    if(length<16||length%4)return unknown;
    const size_t end=std::min({size_t(length),n,size_t(256)});
    bool h265=false,isoImage=false;
    for(size_t at=8;at+4<=end;at+=4){
        if(at==12)continue; // minor version
        if(equal(p,n,at,"avif",4)||equal(p,n,at,"avis",4))return avif;
        if(equal(p,n,at,"heic",4)||equal(p,n,at,"heix",4)||
           equal(p,n,at,"hevc",4)||equal(p,n,at,"hevx",4)||
           equal(p,n,at,"heim",4)||equal(p,n,at,"heis",4)||
           equal(p,n,at,"hevm",4)||equal(p,n,at,"hevs",4))h265=true;
        if(equal(p,n,at,"mif1",4)||equal(p,n,at,"msf1",4))isoImage=true;
    }
    return h265?heic:isoImage?heif:unknown;
}
inline bool matchesExtension(U k,const std::string& ext){
    switch(k){
        case jpeg:return ext==".jpg"||ext==".jpeg"||ext==".jpe";
        case webp:return ext==".webp";
        case tiff:return ext==".tif"||ext==".tiff";
        case gif:return ext==".gif";
        case avif:return ext==".avif";
        case heic:return ext==".heic"||ext==".heif"||ext==".hif";
        case heif:return ext==".heif"||ext==".hif";
        case jxl:return ext==".jxl";
        default:return false;
    }
}
inline bool supportedExtension(const std::string& ext){
    for(U k=jpeg;k<=jxl;++k)if(matchesExtension(k,ext))return true;
    return false;
}
inline bool valid(U k){return k>=jpeg&&k<=jxl;}
inline const char* extension(U k){
    switch(k){
        case jpeg:return ".jpg";case webp:return ".webp";case tiff:return ".tiff";
        case gif:return ".gif";case avif:return ".avif";case heic:return ".heic";
        case heif:return ".heif";case jxl:return ".jxl";default:return "";
    }
}
}
