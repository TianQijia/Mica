// A fixed fitter makes MGD1, HUE1 and VIV1 reproducible
// without a GPU, so a matching change to encode and decode cannot hide drift.
#include "../../src/engine/gpu/common/learn.hpp"
#include <cstdio>
#include <cstdint>
#include <memory>
#include <stdexcept>

#define FIT_API(prefix) \
    extern "C" int prefix##_encode(int,int,int,int,const uint8_t*,uint8_t**,size_t*); \
    extern "C" int prefix##_decode(int,const uint8_t*,size_t,int,int,uint8_t*); \
    extern "C" void prefix##_free(uint8_t*);
FIT_API(mgd)
FIT_API(viv)
FIT_API(hue)
#undef FIT_API

namespace {
struct Fingerprint {
    uint64_t value=14695981039346656037ull;
    void byte(uint8_t b){value=(value^b)*1099511628211ull;}
    void word(uint32_t n){for(int j=0;j<4;j++)byte(uint8_t(n>>(8*j)));}
};
Fingerprint samples,streams;
struct Codec {
    const char* name;
    decltype(&mgd_encode) encode;
    decltype(&mgd_decode) decode;
    decltype(&mgd_free) release;
    int rounds;
    uint64_t input,output;
};
int expectedRounds;
}

int shlearn::fit(const Bins& rows,Weight* weights,int rounds,double& gpuMS){
    if(rounds!=expectedRounds)return 1;
    gpuMS=0;
    for(unsigned i=0;i<contexts;i++){
        samples.word(uint32_t(rows[i].size()));
        for(const auto& row:rows[i]){
            for(auto x:row.x)samples.word(uint16_t(x));
            samples.word(uint16_t(row.target));
            samples.word(uint16_t(row.activity));
        }
        for(unsigned j=0;j<16;j++)weights[i].w[j]=int16_t(int((127*i+457*j+3)%1699)-849);
    }
    return 0;
}

void check(const Codec& codec,int w,int h){
    std::vector<uint8_t> src(size_t(w)*h*3),dst(src.size(),0xab);
    uint32_t seed=(9001u*w)^h;
    for(auto& b:src){
        seed=seed*1664525u+1013904223u;
        b=uint8_t(seed>>24);
    }
    uint8_t* data=nullptr;
    size_t n=0;
    if(codec.encode(0,1,w,h,src.data(),&data,&n))throw std::runtime_error("fit encoding failed");
    std::unique_ptr<uint8_t,decltype(&mgd_free)> owner(data,codec.release);
    streams.word(uint32_t(n));
    for(size_t i=0;i<n;i++)streams.byte(data[i]);
    if(codec.decode(1,data,n,w,h,dst.data())||src!=dst)throw std::runtime_error("fit pixel mismatch");
}

int main(){
    // Fingerprints from the previous implementation: 873cf8d for MGD1,
    // f530f10 for VIV1 and HUE1. Include the training rows in their exact
    // order so the test also covers the real input to the GPU.
    const Codec codecs[]={
        {"MGD1",mgd_encode,mgd_decode,mgd_free,3,0x1792a438fb66c0c4ull,0x618badadbb96af37ull},
        {"VIV1",viv_encode,viv_decode,viv_free,2,0x7b86f4291c3a0583ull,0xc95c9bc0fd13545bull},
        {"HUE1",hue_encode,hue_decode,hue_free,2,0xbc00615a1d3dc6e9ull,0xf55189e34d56b257ull}
    };
    for(const auto& codec:codecs){
        samples={};streams={};expectedRounds=codec.rounds;
        // Narrow strips, five-row wraps, and unequal strip heights.
        check(codec,1024,1);check(codec,1,1024);
        for(int h=4;h<=12;h++)check(codec,257,h);
        check(codec,379,391);check(codec,1099,973);
        if(samples.value!=codec.input || streams.value!=codec.output){
            std::fprintf(stderr,"%s training rows or stream changed\n",codec.name);
            return 1;
        }
        std::printf("PASS %s training samples, stream compatibility and RGB reconstruction\n",codec.name);
    }
}
