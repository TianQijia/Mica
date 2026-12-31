#include "../../src/engine/gpu/common/gpu.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <future>
#include <random>
#include <stdexcept>
using namespace shp;
using Clock = std::chrono::steady_clock;

void need(bool ok) { if (!ok) throw std::runtime_error("CPU/GPU mismatch"); }
bool cpu(const Bytes& rgb, Bytes& pred) {
    bool changed=false;
    for (size_t i=0; i<rgb.size(); ++i) {
        pred[i]=uint8_t(rgb[i]-pred[i]);
        changed |= pred[i]!=0;
    }
    return changed;
}
void edge(size_t n, unsigned seed) {
    Bytes rgb(n), reference(n);
    std::mt19937 rng(seed);
    for (auto& b:rgb) b=uint8_t(rng());
    for (int type=0;type<4;++type) {
        reference=rgb;
        if (type==1) reference.front()++;
        if (type==2) reference.back()--;
        if (type==3) for (auto& b:reference) b=uint8_t(rng());
        Bytes target=reference;
        const bool expect=cpu(rgb,reference);
        bool changed=!expect;
        need(gpuDelta(rgb,target,changed) && changed==expect && target==reference);
    }
}
void bench(size_t n, bool sparse) {
    Bytes rgb(n), original(n), target, expected;
    for (size_t i=0;i<n;++i) {
        rgb[i]=uint8_t(i*37+i/100);
        original[i]=sparse ? rgb[i] : uint8_t(i*5+i/7);
    }
    if (sparse) original.back()++;
    expected=original;
    const bool nonzero=cpu(rgb,expected);
    std::vector<double> times[2];
    for (int round=0;round<10;++round) {
        for (int j=0;j<2;++j) {
            int which=(round+j)%2;
            target=original;
            bool changed=!nonzero;
            auto start=Clock::now();
            if (which) need(gpuDelta(rgb,target,changed));
            else changed=cpu(rgb,target);
            auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
            need(changed==nonzero && target==expected);
            if (round) times[which].push_back(elapsed);
        }
    }
    for (auto& series:times) std::sort(series.begin(),series.end());
    std::printf("%8zu B %-6s CPU %.3f ms GPU %.3f ms\n",n,sparse?"sparse":"dense",times[0][4],times[1][4]);
}
int main() {
    auto start=Clock::now();
    auto name=gpuDevice();
    std::printf("device %s, init %.2f ms\n",name,std::chrono::duration<double,std::milli>(Clock::now()-start).count());
    bool mark=true;
    Bytes a{1,2}, b{3}, empty;
    need(!gpuDelta(a,b,mark) && mark && b==Bytes{3});
    need(!gpuDelta(a,a,mark) && mark && a==Bytes({1,2}));
    need(!gpuDelta(empty,empty,mark) && mark);
    if (!*name) {
        Bytes data{1,2};
        need(!gpuDelta(a,data,mark) && mark && data==a);
        std::puts("backend unavailable, unchanged CPU fallback OK");
        return 0;
    }
    std::vector<std::future<void>> jobs;
    for (size_t n:{1,2,3,4,5,31,32,33,127,128,129,1023,1024,1025,16383,16384,16385,1048576,1048577})
        jobs.push_back(std::async(std::launch::async,edge,n,unsigned(n)));
    for (auto& j:jobs) j.get();
    std::puts("concurrent results, boundaries, zero and wraparound OK");
    for (size_t n:{1088*1632*3,3308*1692*3,3264*4896*3})
        for (bool sparse:{false,true}) bench(n,sparse);
}
