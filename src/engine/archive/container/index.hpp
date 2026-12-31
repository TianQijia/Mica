#pragma once
#include "archive_hash.hpp"
#include "validation.hpp"
#include "../layers/tiles.hpp"
#include "../../common/image_limits.hpp"
#include "../../image/input/convert.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <istream>
#include <string>
#include <vector>

namespace shp {
namespace fs=std::filesystem;
using std::string;
using std::vector;
using u32=uint32_t;
using u64=uint64_t;
static_assert(sizeof(std::streamoff)>=8,"SHPACK requires 64-bit file offsets");

constexpr size_t MiB=1u<<20, blockCap=2*MiB, indexCap=96*MiB, imageCap=maxImageSourceBytes;
constexpr size_t entryCap=250000, maxDepth=24, maxLayers=256, cacheCap=256*MiB;
constexpr char magic[]="SHPACK1\n", tail[]="SHEND1\r\n";
constexpr u64 footer=8+8+32+8;
constexpr u64 alphaCap=shlimit::maxPixels+2*MiB;

bool validPixels(u32 w,u32 h);
void checkMemory(u32 w,u32 h,u64 bytes);
u32 le(const uint8_t* p);
void put(Bytes& b,u32 n);
void wide(Bytes& b,u64 n);
template<class Seq> void append(Bytes& b,const Seq &s){b.insert(b.end(),s.begin(),s.end());}
template<class Seq> void blob(Bytes& b,const Seq &s){require(s.size()<=indexCap);put(b,s.size());append(b,s);}
struct Reader{
    const Bytes& b;size_t pos=0;
    const uint8_t* take(size_t n){
        require(n<=b.size()-pos);auto p=b.data()+pos;pos+=n;return p;
    }
    u32 word(){return le(take(4));}
    u64 big(){u64 a=word();return a|(u64(word())<<32);}
    Hash digest(){Hash h;std::memcpy(h.data(),take(32),32);return h;}
    Bytes bytes(size_t limit){size_t n=word();require(n<=limit);auto p=take(n);return Bytes(p,p+n);}
};
Bytes compressBlock(const Bytes& in,int level);
Bytes inflateBlock(const Bytes& src,size_t size);
Bytes readN(std::istream& in,size_t n);
u32 crc(const uint8_t* p,size_t n);

// Keep SHPACK1 record IDs stable. Only wire formats get a new ID. CPU/GPU
// variants, QCH1 presets and the dual policy share their actual output tag.
enum Kind:u32{Dir,Plain,Alias,Image,Layers,Tiles,Trained,Jpeg,Extended,JpegGrid,Speed,Jxl,Webp,
              TurboImage,VividImage,HueImage,Dictionary,QuickImage,ChromaImage,DenseImage,
              ContextImage,FittedImage,PrismImage,ProImage,PyramidImage,ParallelImage};

struct Block{
    u64 offset;u32 size,packed;
    Hash hash;
};
struct Entry{
    string name;
    Kind type=Plain;
    u32 mode=0644,w=0,h=0,link=0,depth=0;
    u64 size=0,stored=0;
    Hash hash{},pixels{};
    Bytes recipe; // empty for native SHC streams
    vector<Tile> layers;
    vector<u32> ids;
    bool image()const{return (type>=Image&&type<=Trained)||(type>=Speed&&type<=ParallelImage);}
    bool composite()const{return type==Layers||type==Tiles;}
};
struct Index{
    vector<Block> blocks;
    vector<Entry> rows;
    u64 original=0,packed=0;
    Bytes serialize()const;
    void parse(const Bytes& bytes,u64 end);
};
}
