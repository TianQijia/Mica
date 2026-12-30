// Link only graph.cpp and this file. A fixed fitter makes MGD1 reproducible
// without a GPU, so a matching change to encode and decode cannot hide drift.
#include "../../image/native/learn.hpp"
#include <cstdio>
#include <cstdint>
#include <memory>
#include <stdexcept>

extern "C" int mgd_encode(int,int,int,int,const uint8_t*,uint8_t**,size_t*);
extern "C" int mgd_decode(int,const uint8_t*,size_t,int,int,uint8_t*);
extern "C" void mgd_free(uint8_t*);

namespace {
struct Fingerprint {
    uint64_t value=14695981039346656037ull;
    void byte(uint8_t b){value=(value^b)*1099511628211ull;}
    void word(uint32_t n){for(int j=0;j<4;j++)byte(uint8_t(n>>(8*j)));}
};
Fingerprint samples,streams;
}

int shlearn::fit(const Bins& rows,Weight* weights,int rounds,double& gpuMS){
    if(rounds!=3)return 1;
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

void check(int w,int h){
    std::vector<uint8_t> src(size_t(w)*h*3),dst(src.size(),0xab);
    uint32_t seed=(9001u*w)^h;
    for(auto& b:src){
        seed=seed*1664525u+1013904223u;
        b=uint8_t(seed>>24);
    }
    uint8_t* data=nullptr;
    size_t n=0;
    if(mgd_encode(0,1,w,h,src.data(),&data,&n))throw std::runtime_error("MGD1 encoding failed");
    std::unique_ptr<uint8_t,decltype(&mgd_free)> owner(data,mgd_free);
    streams.word(uint32_t(n));
    for(size_t i=0;i<n;i++)streams.byte(data[i]);
    if(mgd_decode(1,data,n,w,h,dst.data())||src!=dst)throw std::runtime_error("MGD1 pixel mismatch");
}

int main(){
    // Narrow strips, both sides of the five-row wrap, and unequal strip heights.
    check(1024,1);check(1,1024);
    for(int h=4;h<=12;h++)check(257,h);
    check(379,391);check(1099,973);
    // FNV-1a fingerprints from the original full-plane implementation (873cf8d).
    if(samples.value!=0x1792a438fb66c0c4ull)throw std::runtime_error("MGD1 training samples changed");
    if(streams.value!=0x618badadbb96af37ull)throw std::runtime_error("MGD1 bitstream changed");
    std::puts("PASS MGD1 training samples, stream compatibility and RGB reconstruction");
}
