// Private host probe. Built outside the checkout with mica-bench's compiler, definitions,
// archive libraries and embedded resources. No production translation unit is edited.
#include "src/engine/image/services/stream.hpp"
#include "src/engine/image/services/modes.hpp"
#include "src/engine/gpu/common/formats/gsc1.hpp"
#include "src/engine/archive/container/archive_hash.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <array>
#include <iomanip>
#include <filesystem>
#include <cstring>
#include <sstream>
using namespace mica::gsc;
using Clock=std::chrono::steady_clock;
static std::string digest(const Byte* src,size_t len) {
    std::ostringstream ss;
    ss << std::hex << std::setfill('0');
    for (auto c:shp::sha(src,len)) ss<<std::setw(2)<<unsigned(c);
    return ss.str();
}
int main(int argc,char** argv) {
    try {
        check(argc==6,"raw-directory, backend, jobs, preset, rounds");
        const std::string backend(argv[2]),preset(argv[4]);
        const bool first=backend=="speed";
        const auto jobs=std::stoul(argv[3]),rounds=std::stoul(argv[5]);
        check((jobs==1||jobs==4)&&rounds,"unsupported settings");
        const Preset p=preset=="default"?Preset::normal:Preset::fast;
        std::unique_ptr<Codec> codec;
        if(first)shstudio::prepareCodec(shmode::Speed);
        else {
            codec=std::make_unique<Codec>(parseBackend(backend),unsigned(jobs));
            check(backendKey(codec->backend())==backend,"unexpected backend");
        }
        std::cout<<"index,pass,backend,jobs,preset,mode,bytes,encode_ns,decode_ns,fit_count,samples,nonzero,device_peak,sha256,pixel_sha256\n";
        for(int i=0;i<13;++i) {
            auto path=std::filesystem::u8path(argv[1])/((i<10?"0":"")+std::to_string(i)+".bin");
            std::ifstream in(path,std::ios::binary);
            std::array<U,3> head{};
            in.read(reinterpret_cast<char*>(head.data()),12);
            auto [w,h,c]=head;
            check(in.good()&&w&&h&&w<=32768&&h<=32768&&(c==3||c==4),"invalid raster");
            Bytes pixels(size_t(w)*h*c);
            in.read(reinterpret_cast<char*>(pixels.data()),pixels.size());
            check(in.good()&&in.peek()==EOF,"truncated raster");
            std::string raw=digest(pixels.data(),pixels.size());
            shstudio::Image image;image.w=w;image.h=h;
            if(c==3)image.rgb=pixels;else {
                image.rgb.resize(size_t(w)*h*3);
                image.alpha.resize(size_t(w)*h);
                for(size_t k=0;k<size_t(w)*h;k++){
                    std::memcpy(image.rgb.data()+3*k,pixels.data()+4*k,3);
                    image.alpha[k]=pixels[4*k+3];
                }
            }
            std::string gold;
            for(unsigned pass=0;pass<=rounds;++pass) {
                Clock::time_point a,b,e;
                size_t n,peak=0;
                Wide fits=0,samples=0,nonzero=0;
                std::string mode,hash;
                if(first) {
                    int m=shmode::Speed;
                    std::string detail;
                    a=Clock::now();
                    auto coded=shstudio::encodeStream(image,m,detail);
                    b=Clock::now();
                    auto result=shstudio::decodeStream(coded,m);
                    e=Clock::now();
                    check(result==image && coded.size()>=4 && m==shmode::Speed,"SPD1 mismatch");
                    mode.assign((const char*)coded.data(),4);
                    check(mode=="SPD1"||mode=="SRA1","unexpected legacy stream");
                    n=coded.size();hash=digest(coded.data(),n);
                } else {
                    auto* stats=codec->cpuStatistics();
                    auto old=stats?*stats:cpu::Statistics{};
                    a=Clock::now();
                    auto coded=codec->encodeImage(pixels.data(),w,h,c,0,p);
                    b=Clock::now();
                    auto restored=codec->decodeImage(coded.data,coded.size);
                    e=Clock::now();
                    auto f=Frame::read(coded.data,coded.size);
                    check(f.width==w&&f.height==h&&f.channels==c&&restored.size==pixels.size()&&!std::memcmp(restored.data,pixels.data(),pixels.size()),"pixel mismatch");
                    mode=std::to_string(f.mode);
                    n=coded.size;hash=digest(coded.data,n);
                    peak=codec->devicePeak();
                    if(stats) {
                        fits=stats->fits-old.fits;samples=stats->samples-old.samples;nonzero=stats->nonzero-old.nonzero;
                        check(stats->encoded[f.mode]==old.encoded[f.mode]+1,"encode path counter");
                        check(stats->decoded[f.mode]==old.decoded[f.mode]+1,"decode path counter");
                        check(peak==0,"CPU path used device buffers");
                        check(f.mode!=5 || (fits==1 && samples>0 && nonzero>0),"missing CPU mode 5 fit");
                    } else check(backend=="cuda"&&peak>0,"CUDA path not used");
                }
                if(pass==0) gold=hash;
                check(hash==gold,"non-deterministic replay");
                auto ns=[](auto delta){return std::chrono::duration_cast<std::chrono::nanoseconds>(delta).count();};
                std::cout<<i<<','<<pass<<','<<backend<<','<<jobs<<','<<preset<<','<<mode<<','<<n<<','<<ns(b-a)<<','<<ns(e-b)<<','<<fits<<','<<samples<<','<<nonzero<<','<<peak<<','<<hash<<','<<raw<<'\n';
            }
        }
        return 0;
    } catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
