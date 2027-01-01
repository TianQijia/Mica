// In-memory codec benchmark. Not linked into either app or its CLI.
// Use the production SHC encoders and decoder, including alpha and checksums.
#ifdef __APPLE__
#import <Foundation/Foundation.h>
#define MICA_POOL @autoreleasepool
#else
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#define MICA_POOL
#endif
#include "../../src/engine/image/services/stream.hpp"
#include "../../src/engine/image/services/modes.hpp"
#include <chrono>
#include <cstdio>
#include "standards.hpp"
#if defined(MICA_CUDA) || defined(MICA_METAL) || defined(MICA_GSC_CPU)
#include "../../src/engine/gpu/common/formats/gsc1.hpp"
#endif
#include <array>
#include <iostream>

namespace {
using namespace std::chrono;
using shstudio::Image;
using Buf=shstudio::Buffer;
using Byte=std::uint8_t;
using Error=std::runtime_error;
constexpr int modeCount=shmode::Auto+1;
constexpr const char* modeNames[]={
    "metal","cpu","chroma","dense","context","fastmetal","fastcpu",
    "turbo","fitted","prism","pro","fusion","dict","quick","quality",
    "light","archive","metalfit","vivid","hue","speed","jxl1","jxl","jxl7","webp","auto"
};
static_assert(std::size(modeNames)==modeCount);
static_assert([]{
    for(int i=0;i<modeCount;++i)if(shmode::parse(modeNames[i])!=i)return false;
    return true;
}());

struct Raster {
    Image im;
    Buf pixels;
    int channels;
    bool readNext(){
        uint32_t header[3];
        if(!std::cin.read(reinterpret_cast<char*>(header),sizeof(header))){
            if(!std::cin.gcount()&&std::cin.eof())return false;
            throw Error("short input header");
        }
        auto [w,h,c]=header;
        if(c!=3&&c!=4)throw Error("expected RGB or RGBA");
        shstudio::validate(w,h,0);
        const size_t n=size_t(w)*h;
        channels=int(c);
        im.w=int(w); im.h=int(h);
        pixels.resize(n*c);
        if(!std::cin.read(reinterpret_cast<char*>(pixels.data()),pixels.size()))
            throw Error("short input raster");
        if(c==3)im.rgb=pixels;
        else{
            im.rgb.resize(3*n);
            im.alpha.resize(n);
            for(size_t i=0;i<n;i++){
                std::memcpy(im.rgb.data()+3*i,pixels.data()+4*i,3);
                im.alpha[i]=pixels[4*i+3];
            }
        }
        return true;
    }
};

using Tick=steady_clock::time_point;
int64_t ns(Tick a,Tick b){return duration_cast<nanoseconds>(b-a).count();}

void measure(const Raster& src,const std::string& name,int round){
    const auto& im=src.im;
    bool lossy=name=="jpeg-q75";
    if(lossy&&src.channels==4)return;
    const auto slot=std::find(std::begin(modeNames),std::end(modeNames),name);
    Buf stream;
    const Byte* encodedData=nullptr;
    size_t encodedSize=0;
    Tick start,encoded,decoded;
    uint64_t squaredError=0;
    std::string route=name;
#if defined(MICA_CUDA) || defined(MICA_METAL) || defined(MICA_GSC_CPU)
    if(name=="gsc1"||name=="gsc1-fast"){
        // Keep context initialization outside the same boundaries as prepare().
        // Both timers include transfers, framing, checksums and synchronization.
        static mica::gsc::Codec codec;
        const auto preset=name=="gsc1"?mica::gsc::Preset::normal:mica::gsc::Preset::fast;
        start=steady_clock::now();
        const auto packet=codec.encodeImage(src.pixels.data(),im.w,im.h,src.channels,0,preset);
        encoded=steady_clock::now();
        const auto restored=codec.decodeImage(packet.data,packet.size);
        decoded=steady_clock::now();
        auto f=mica::gsc::Frame::read(packet.data,packet.size);
        if(f.width!=unsigned(im.w)||f.height!=unsigned(im.h)||f.channels!=unsigned(src.channels)||
           f.stride!=f.width*f.channels || restored.size!=src.pixels.size() ||
           std::memcmp(restored.data,src.pixels.data(),restored.size))throw Error("GSC1 changed the raster");
        encodedData=packet.data;
        encodedSize=packet.size;
        route="gsc1-"+std::to_string(f.mode);
    }else
#endif
    if(slot!=std::end(modeNames)){
        int mode=int(slot-std::begin(modeNames));
        shstudio::prepareCodec(mode);
        std::string detail;
        start=steady_clock::now();
        stream=shstudio::encodeStream(im,mode,detail);
        if(stream.empty())throw Error("SHC encode failed");
        encoded=steady_clock::now();
        const auto restored=shstudio::decodeStream(stream,mode);
        decoded=steady_clock::now();
        if(!(im==restored))throw Error("SHC round trip changed pixels");
        route=modeNames[mode];
    }else{
        start=steady_clock::now();
        stream=reference::encode(name,im.w,im.h,src.channels,src.pixels.data());
        encoded=steady_clock::now();
        const auto restored=reference::decode(name,im.w,im.h,src.channels,stream);
        decoded=steady_clock::now();
        if(stream.empty()||restored.size()!=src.pixels.size())throw Error("invalid reference output");
        if(lossy){
            for(size_t i=0;i<restored.size();i++){
                const int delta=int(restored[i])-src.pixels[i];
                squaredError+=delta*delta;
            }
        }else if(restored!=src.pixels)throw Error("reference round trip changed pixels");
    }
    if(!round)return;
    // Histograms and cross-checks are outside both timers. Emit a row only
    // after validating the entire image, including RGB at zero alpha.
    std::array<uint64_t,256> bins{};
    if(!encodedData){encodedData=stream.data();encodedSize=stream.size();}
    for(size_t i=0;i<encodedSize;++i)++bins[encodedData[i]];
    std::cout<<round<<' '<<name<<' '<<route<<' '<<encodedSize<<' '
             <<ns(start,encoded)<<' '<<ns(encoded,decoded)<<' '<<squaredError;
    for(auto n:bins)std::cout<<' '<<n;
    std::cout<<'\n';
}
}

// Python sends one packed little-endian (width, height, channels) tuple and
// one byte raster at a time. No image paths or metadata reach the encoders.
int main(int argc,char** argv){
#ifdef _WIN32
    // Preserve all input bytes (including 0x1a and CR LF) and the LF-only
    // response terminator used by the Python protocol.
    if(_setmode(_fileno(stdin),_O_BINARY)==-1 ||
       _setmode(_fileno(stdout),_O_BINARY)==-1)return 1;
#endif
    if(argc<4)return 2;
    std::string mode;
    size_t index=0;
    try{
        std::ios_base::sync_with_stdio(false);
        const int rounds=std::stoi(argv[1]);
        const bool warm=std::stoi(argv[2])!=0;
        const int count=argc-3;
        if(rounds<1)return 2;
        for(;;++index) MICA_POOL {
            Raster src;
            if(!src.readNext())break;
            for(int r=warm?0:1;r<=rounds;r++)for(int i=0;i<count;++i) MICA_POOL {
                mode=argv[3+(index+r+count-1+i)%count];
                measure(src,mode,r);
            }
            std::cout<<"END"<<std::endl;
        }
    }catch(const std::exception& e){
        std::cerr<<"image "<<index+1<<" "<<mode<<" "<<e.what()<<std::endl;
        return 1;
    }
    return 0;
}
