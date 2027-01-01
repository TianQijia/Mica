// Verify the native CPU SIMD 12-tap predictor against the scalar wire rule,
// and exercise the real SPD2 fitted raster encoder/decoder. The optional
// --frame-dir output supports byte-for-byte cross-build A/B comparisons.
#include "../../src/engine/cpu/gsc/codec.hpp"
#include "../../src/engine/cpu/gsc/rules.hpp"
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>

using namespace mica::gsc;
namespace dot=mica::gsc::cpu::simd;

namespace {
struct Rng {
    U v=0x4d696361;
    U next() { v^=v<<13;v^=v>>17;v^=v<<5;return v; }
    int bounded(int limit) { return int(next()%U(2*limit+1))-limit; }
};
using clock_type=std::chrono::steady_clock;
double elapsed(clock_type::time_point begin) {
    return std::chrono::duration<double,std::milli>(clock_type::now()-begin).count();
}
void exact(const int* f,const short* c) {
    int64_t expected=0;
    for(U j=0;j<12;++j) expected+=int64_t(f[j])*c[j];
    check(expected>=std::numeric_limits<int>::min()&&expected<=std::numeric_limits<int>::max(),
          "Dot test escaped legal integer range");
    check(dot::dot12Scalar(f,c)==expected&&dot::dot12Native(f,c)==expected&&
          dot::dot12(f,c)==expected,"SPD2 SIMD/scalar dot product mismatch");
}
Wide testDots() {
    // Deliberately unaligned relative to 128 bits, but still naturally
    // aligned for int and short. Each tail has exactly twelve elements.
    alignas(16) int fStorage[13]{};
    alignas(16) short cStorage[13]{};
    int* f=fStorage+1;
    short* c=cStorage+1;
    Wide count=0;
    auto checkDot=[&] {exact(f,c);++count;};
    constexpr int F=dot::featureBound,C=dot::coefficientBound;
    for(int fv:{-F,F}) for(int cv:{-C,C}) {
        std::fill_n(f,12,fv);std::fill_n(c,12,short(cv));checkDot();
    }
    // Test every legal-domain value in every lane at critical coefficient
    // extremes and vice versa, including the last four loads.
    for(U j=0;j<12;++j) {
        std::fill_n(f,12,0);std::fill_n(c,12,short(0));
        for(int fv=-F;fv<=F;++fv) for(int cv:{-C,-1,0,1,C}) {
            f[j]=fv;c[j]=short(cv);checkDot();
        }
        for(int cv=-C;cv<=C;++cv) for(int fv:{-F,-1,0,1,F}) {
            f[j]=fv;c[j]=short(cv);checkDot();
        }
    }
    for(U signs=0;signs<(1u<<12);++signs) {
        for(U j=0;j<12;++j) {
            f[j]=(signs>>j)&1?F:-F;
            c[j]=short((signs>>((j+5)%12))&1?C:-C);
        }
        checkDot();
    }
    Rng rng;
    for(U i=0;i<100000;++i) {
        for(U j=0;j<12;++j) {f[j]=rng.bounded(F);c[j]=short(rng.bounded(C));}
        checkDot();
    }
    return count;
}
Wide testFeatures() {
    Rng rng;
    std::array<short,gsc_fit::coeffs> c{};
    for(auto& v:c) v=short(rng.bounded(dot::coefficientBound));
    constexpr U edges[]{0x00000000u,0xffffffffu,0x00ff00ffu,0xff00ff00u,
                        0x0000ffffu,0xff00ffffu,0xffffff00u,0x7f807f80u};
    Wide count=0;
    for(U i=0;i<25000;++i) {
        std::array<U,17> v{};
        for(auto& p:v) p = i<5000?edges[rng.next()%8]:rng.next();
        gsc_fit::Neighborhood n{{v[0],v[1],v[2],v[3],v[4],v[5],v[6],v[7],v[8],v[9]},
                                 v[10],v[11],v[12],v[13],v[14],v[15]};
        for(U k=0;k<4;++k) {
            auto f=n.feature(k,v[16]);
            for(U j=0;j<12;++j)
                check(std::abs(f.f[j])<=dot::featureBound,"Actual SPD2 feature outside proven SIMD domain");
            check(f.group<gsc_fit::coeffs/12,"Invalid SPD2 feature group");
            exact(f.f,c.data()+f.group*12);
            check(f.sum(c.data())==dot::dot12Scalar(f.f,c.data()+f.group*12),
                  "Actual Features::sum SIMD integration mismatch");
            ++count;
        }
    }
    return count;
}
struct alignas(16) Inputs {int f[12];short c[12];};
template<class Dot>
std::pair<double,int64_t> benchDot(const std::vector<Inputs>& values,Dot calc) {
    int64_t checksum=0;
    auto begin=clock_type::now();
    for(U pass=0;pass<128;++pass)
        for(size_t j=0;j<values.size();++j) {
            const auto& v=values[(j+pass)&(values.size()-1)];
            checksum+=calc(v.f,v.c);
        }
    return {elapsed(begin),checksum};
}
void microbench() {
    std::vector<Inputs> values(8192);
    Rng rng;
    for(auto& v:values)
        for(U i=0;i<12;++i) {v.f[i]=rng.bounded(dot::featureBound);v.c[i]=short(rng.bounded(dot::coefficientBound));}
    std::array<double,5> scalar{},native{};
    for(U i=0;i<scalar.size();++i) {
        auto a=benchDot(values,[](auto f,auto c){return dot::dot12Scalar(f,c);});
        auto b=benchDot(values,[](auto f,auto c){return dot::dot12Native(f,c);});
        check(a.second==b.second,"SPD2 dot microbenchmark checksum mismatch");
        scalar[i]=a.first;native[i]=b.first;
    }
    std::sort(scalar.begin(),scalar.end());std::sort(native.begin(),native.end());
    std::cout<<"DOT12 1048576 evaluations each, median 5 runs:"
             <<" scalar_ms="<<scalar[2]<<" "<<dot::nativeName()<<"_ms="<<native[2]<<"\n";
}
Bytes raster(U w,U h,U c) {
    Bytes raw(size_t(w)*h*c);
    Rng rng;
    for(U y=0;y<h;++y) for(U x=0;x<w;++x) {
        U at=(y*w+x)*c;
        const int green=int((3*x+5*y+((x^y)&15))&255);
        raw[at]=Byte(std::clamp(green+int((x/5+y)%31)-15+rng.bounded(2),0,255));
        raw[at+1]=Byte(green);
        raw[at+2]=Byte(std::clamp(green-int((y/3+x)%47)+23+rng.bounded(3),0,255));
        if(c==4) raw[at+3]=Byte((x+y/3)&255);
    }
    return raw;
}
void writeBytes(const std::filesystem::path& path,const Bytes& data) {
    std::ofstream file(path,std::ios::binary);
    check(bool(file),"Cannot open frame fixture output");
    file.write(reinterpret_cast<const char*>(data.data()),std::streamsize(data.size()));
    check(bool(file),"Cannot write frame fixture output");
}
void checkFrame(U w,U h,U c,Preset preset,
                const std::filesystem::path& out,bool bench=false) {
    const auto raw=raster(w,h,c);
    cpu::Codec codec(1);
    auto encode=[&] {
        auto view=codec.encodeImage(raw.data(),w,h,c,w*c,preset);
        const auto frame=Frame::read(view.data,view.size);
        const auto& stat=codec.statistics();
        check(frame.mode==Frame::regression&&stat.fits&&stat.samples&&stat.nonzero,
              "Fixture did not execute real fitted SPD2 mode 5");
        return view.copy();
    };
    auto decode=[&](const Bytes& packed) {
        const auto restored=codec.decodeImage(packed.data(),packed.size());
        check(restored.size==raw.size()&&!std::memcmp(restored.data,raw.data(),raw.size()),
              "Fitted SPD2 SIMD raster round trip mismatch");
    };
    auto packed=encode();
    decode(packed);
    // The CPU implementation is deterministic with multiple independent
    // region workers. Check the exact bytes (not only the pixel hash).
    cpu::Codec parallel(3);
    auto other=parallel.encodeImage(raw.data(),w,h,c,w*c,preset).copy();
    check(other==packed,"Fitted SIMD packet differs with worker count");
    const auto stem=std::to_string(w)+"x"+std::to_string(h)+"-"+std::to_string(c)+
                    (preset==Preset::fast?"-fast":"-default");
    if(!out.empty()) {
        writeBytes(out/(stem+".raw"),raw);
        writeBytes(out/(stem+".gsc"),packed);
    }
    std::cout<<"MODE5 "<<stem<<" raw="<<raw.size()<<" packed="<<packed.size()
             <<" fits="<<codec.statistics().fits<<" samples="<<codec.statistics().samples
             <<" nonzero="<<codec.statistics().nonzero<<"\n";
    if(bench) {
        std::array<double,5> encodeMs{},decodeMs{};
        for(U i=0;i<encodeMs.size();++i) {
            auto start=clock_type::now();
            auto current=encode();
            encodeMs[i]=elapsed(start);
            check(current==packed,"Non-deterministic fitted fixture");
            start=clock_type::now();
            decode(current);
            decodeMs[i]=elapsed(start);
        }
        std::sort(encodeMs.begin(),encodeMs.end());std::sort(decodeMs.begin(),decodeMs.end());
        std::cout<<"FIT FRAME A/B median 5 measured after warmup jobs=1:"
                 <<" encode_ms="<<encodeMs[2]<<" decode_ms="<<decodeMs[2]<<"\n";
    }
}
}
int main(int argc,char** argv) {
    try {
        std::filesystem::path out;
        bool bench=false;
        for(int i=1;i<argc;++i) {
            if(std::string(argv[i])=="--frame-dir"&&i+1<argc) out=argv[++i];
            else if(std::string(argv[i])=="--bench") bench=true;
            else return 2;
        }
        if(!out.empty()) std::filesystem::create_directories(out);
        const auto dots=testDots(),features=testFeatures();
        std::cout<<"PASS SIMD "<<dot::selectedName()<<" vs scalar: "<<dots<<" direct, "
                 <<features<<" actual feature vectors\n";
        if(bench) microbench();
        checkFrame(513,129,3,Preset::normal,out,bench);
        checkFrame(257,131,4,Preset::normal,out);
        // Fast's fitted threshold is one million pixels; exercise the exact
        // same 12-tap prediction path rather than only fast linear mode.
        checkFrame(1024,1024,3,Preset::fast,out);
        return 0;
    } catch(const Error& e) {std::cerr<<e.what()<<'\n';return 1;}
}
