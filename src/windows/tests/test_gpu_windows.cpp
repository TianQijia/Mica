#include "../gpu_windows.hpp"
#include "../../archive/gpu_zstd.hpp"
#include "../../image/native/learn.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <stdexcept>

using shp::Bytes;
extern "C" {
int pyr_init(const uint8_t*,size_t,int);
int pyr_encode(int,int,int,int,const uint8_t*,uint8_t**,size_t*);
int fast_encode(int,int,int,int,const uint8_t*,uint8_t**,size_t*);
int pyr_decode(int,const uint8_t*,size_t,int,int,uint8_t*);
int fast_decode(int,const uint8_t*,size_t,int,int,uint8_t*);
void pyr_free(uint8_t*);
void fast_free(uint8_t*);
}

void need(bool ok,const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void checkTraining() {
    // Each pair of features is correlated but independent of other pairs.
    // Solve these 2x2 blocks directly as a reference for the GPU's full
    // Gauss-Jordan solver. Include empty, partial and multi-chunk contexts.
    shlearn::Bins data;
    for (unsigned c=1;c<shlearn::contexts;++c) {
        for (unsigned i=0;i<125+c;++i) {
            shlearn::Row row{};
            const unsigned j=i%16;
            row.x[j]=int16_t((32+(i%5)*8)*((i/16)%2 ? -1 : 1));
            row.x[j^1]=int16_t(4+4*(i%3));
            row.target=int16_t(row.x[j]*(int((c+j)%9)-4));
            row.activity=int16_t(i%17);
            data[c].push_back(row);
        }
    }
    int reference[shlearn::contexts][16]{};
    for (int pass=0;pass<3;++pass) {
        shlearn::Weight weights[shlearn::contexts]{};
        double gpuMs=-1;
        need(shlearn::fit(data,weights,pass+1,gpuMs)==0,"training failed");
        need(std::isfinite(gpuMs) && gpuMs>=0,"invalid training time");
        for (unsigned c=0;c<shlearn::contexts;++c) for (unsigned j=0;j<16;j+=2) {
            double xx=64,zz=64,xz=0,xy=0,zy=0;
            for (const auto& row:data[c]) {
                const double x=row.x[j],z=row.x[j+1],y=row.target;
                const double e=y-(x*reference[c][j]+z*reference[c][j+1])/1024.;
                const double w=pass ? 1./(0.5+std::abs(e)) : 1./(1+0.05*row.activity);
                xx+=x*x*w;
                zz+=z*z*w;
                xz+=x*z*w;
                xy+=x*y*w;
                zy+=z*y*w;
            }
            const double det=xx*zz-xz*xz;
            const double slopes[]{(zz*xy-xz*zy)/det,(xx*zy-xz*xy)/det};
            for (unsigned k=0;k<2;++k) {
                int expected=int(std::nearbyint(std::clamp(slopes[k]*1024.,-3072.,3072.)));
                need(std::abs(expected-weights[c].w[j+k])<=1,"incorrect Q10 coefficient");
                reference[c][j+k]=weights[c].w[j+k];
            }
        }
        std::printf("IRLS %d passes, GPU %.3f ms\n",pass+1,gpuMs);
    }
    // Large collinear context whose normal-equation diagonal exceeds 2^30
    // (where a fixed +64.0 ridge vanishes in float32). Must remain finite
    // and accurate instead of blowing up to saturated -3072 weights.
    // Pivot order matters for nearly singular data. Exercise every order
    // of the four features, matching the Metal regression test.
    int order[]={0,1,2,3};
    do {
        shlearn::Bins collinear;
        collinear[0].reserve(4000);
        for (int i=0;i<4000;++i) {
            shlearn::Row row{};
            const int a=(i%2 ? 1 : -1)*(1000+(i%7)*300);
            const int b=((i/3)%2 ? 1 : -1)*(800+(i%5)*250);
            const int features[]={a,b,a+b,a-b};
            for (int k=0;k<4;k++) row.x[k]=int16_t(features[order[k]]);
            row.target=int16_t(a/2);
            collinear[0].push_back(row);
        }
        shlearn::Weight cw[shlearn::contexts]{};
        double cMs=-1;
        need(shlearn::fit(collinear,cw,3,cMs)==0,"collinear training failed");
        const double point[]={1000.,800.,1800.,200.};
        double pred=0.;
        for (int k=0;k<4;k++) pred+=point[order[k]]*cw[0].w[k]/1024.;
        need(std::abs(pred-500.)<20.,"collinear prediction diverged");
    } while (std::next_permutation(std::begin(order),std::end(order)));
    std::puts("verified all 24 collinear feature orders");
}

void checkNeural(const Bytes& model) {
    std::mt19937 random(17);
    constexpr int w=257,h=131;
    Bytes rgb(w*h*3);
    for (auto& b:rgb) b=uint8_t(random());
    for (int threads:{1,8}) {
        const auto encode=threads==1 ? pyr_encode : fast_encode;
        const auto decode=threads==1 ? pyr_decode : fast_decode;
        const auto release=threads==1 ? pyr_free : fast_free;
        Bytes reference;
        for (int gpu:{0,1}) {
            need(!pyr_init(model.data(),model.size(),gpu),"model initialization failed");
            uint8_t* data=nullptr;
            size_t n=0;
            need(!encode(0,threads,w,h,rgb.data(),&data,&n),"neural encode failed");
            Bytes stream(data,data+n);
            release(data);
            if (!gpu) reference=stream;
            else need(stream==reference,"CPU and GPU streams differ");
        }
        for (int gpu:{0,1}) {
            Bytes restored(rgb.size());
            need(!pyr_init(model.data(),model.size(),gpu),"model reload failed");
            need(!decode(threads,reference.data(),reference.size(),w,h,restored.data()) && restored==rgb,
                 "neural round trip failed");
        }
        std::printf("%s CPU and GPU streams identical\n",threads==1 ? "PYM1" : "PYF1");
    }
}

namespace scalar {
// Compile the same match finder as ordinary C++ with byte-addressable
// inputs. Check the D3D11 unaligned loads, two dispatches and atomic
// indexing against every scalar candidate, including the odd-length tail.
using uint=uint32_t;
using Source=const uint8_t*;
using Slots=uint*;
using Table=const uint*;
using std::min;
struct uint4 { uint x,y,z,w; };
uint word4(Source s,uint p) { uint v; std::memcpy(&v,s+p,4); return v; }
uint byteAt(Source s,uint p) { return s[p]; }
void keepMax(Slots slots,uint i,uint v) { slots[i]=std::max(slots[i],v); }
#include "../../archive/gpu_zstd_match.inc"

void checkMatches() {
    constexpr uint n=262147;
    std::mt19937 rng(123);
    Bytes bytes(n);
    for (uint i=0;i<n;++i) {
        if (i%4096<64) bytes[i]=55;
        else if (i<32768 || (i>>13)%3==1) bytes[i]=uint8_t(rng());
        else bytes[i]=bytes[i-32768];
    }
    const shp::zstdgpu::Config config{n,((n+1023)/1024)*2048,6,48};
    const uint4 cfg{config.n,config.first,config.depth,config.maxMatch};
    std::vector<uint> table(config.words()),expected(n);
    for (uint p=0;p<n;++p) indexPosition(bytes.data(),table.data(),cfg,p);
    for (uint p=0;p<n;++p) expected[p]=bestMatch(bytes.data(),table.data(),cfg,p);
    need(shp::zstdgpu::matches(bytes,config,[&](const uint* hits) {
        return std::equal(expected.begin(),expected.end(),hits);
    }),"Zstandard match candidates differ from scalar reference");
}
}

void checkArchive() {
    scalar::checkMatches();
    Bytes small(262143),out{42};
    need(!shp::gpuZstd(small,out,3) && out==Bytes{42},"invalid block changed output");
    for (size_t n:{262144,262145,2097152}) {
        Bytes input(n),frame;
        for (size_t i=0;i<n;++i) input[i]=uint8_t((i%313)*31);
        for (int level:{1,8}) {
            need(shp::gpuZstd(input,frame,level),"GPU Zstandard failed");
            need(!frame.empty() && frame.size()<n/4,"expected long Zstandard matches");
        }
    }
    // Guard invalid/out-of-bounds configs cleanly without throwing private exceptions.
    const Bytes tiny(16,1);
    need(!shp::zstdgpu::matches(tiny,{0,2048,6,48},[](const uint32_t*){return true;}),"accepted zero-length match");
    need(!shp::zstdgpu::matches(tiny,{32,2048,6,48},[](const uint32_t*){return true;}),"accepted short input");
    need(!shp::zstdgpu::matches(tiny,{65536u*256u,2048,6,48},[](const uint32_t*){return true;}),"accepted oversized dispatch");
    // Zero-padded tail of a second dispatch and an isolated byte change.
    Bytes rgb((48u<<20)+3,42),prediction=rgb;
    prediction.back()=43;
    bool changed=false;
    need(shp::gpuDelta(rgb,prediction,changed) && changed,"delta across chunks failed");
    need(prediction.back()==255 &&
        std::all_of(prediction.begin(),prediction.end()-1,[](uint8_t b){return b==0;}),"delta mismatch");
    // Exercise Zstd matching again after 48 MiB gpuDelta expanded output[0]
    // to verify right-sized UAV clearing preserves scalar parity.
    scalar::checkMatches();
    std::puts("verified GPU Zstandard and chunked delta");
}

int main(int argc,char** argv) try {
    if (argc!=2) return 2;
    const std::string choice=argv[1];
    std::ifstream file("src/image/models/pyramid.bin",std::ios::binary);
    Bytes model(std::istreambuf_iterator<char>(file),{});
    need(!pyr_init(model.data(),model.size(),0),"missing/invalid pyramid.bin");
    std::puts(shp::gpuDevices().c_str());
    const auto name=shp::gpuDevice();
    const auto cards=shp::gpuAdapters();
    if (choice=="cpu" || choice=="invalid") {
        need(!*name,"unexpected GPU selected");
        Bytes input(262144),out{1};
        need(!shp::gpuZstd(input,out,4) && out==Bytes{1},"disabled Zstandard modified output");
        need(pyr_init(model.data(),model.size(),1)!=0,"unexpected neural device");
        shlearn::Bins data;
        shlearn::Weight weights[shlearn::contexts]{};
        data[0].push_back(shlearn::Row{});
        double ms=7;
        need(shlearn::fit(data,weights,1,ms)!=0 && ms==7,"unexpected training device");
        return 0;
    }
    const auto eligible=[&](const auto& a) {
        return choice=="auto" || (choice=="nvidia" && a.vendor==0x10de)
            || (choice=="amd" && a.vendor==0x1002)
            || (choice=="intel" && a.vendor==0x8086) || choice==std::to_string(a.index);
    };
    if (std::none_of(cards.begin(),cards.end(),eligible)) return 77;
    need(std::any_of(cards.begin(),cards.end(),[&](const auto& a) {
        return eligible(a) && a.name==name;
    }),"wrong GPU selected");
    checkTraining();
    checkNeural(model);
    checkArchive();
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}
