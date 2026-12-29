// Standalone layer and dynamic-dictionary regression tests (no images needed).
#include "../layers.hpp"
#include "../tiles.hpp"
#include <algorithm>
#include <cassert>
#include <cstring>
#include <iostream>
#include <random>
#include <stdexcept>

using namespace shp;
namespace {
std::mt19937 rng{32};

Picture randomPic(uint32_t w,uint32_t h) {
    Picture p{w,h,Bytes(w*h*3)};
    for (auto& c:p.rgb) c=uint8_t(rng());
    return p;
}

template<class Fn> void rejects(Fn fn) {
    try { fn(); } catch (const std::runtime_error&) { return; }
    throw std::runtime_error("Expected invalid input to be rejected");
}
}

int main() {
    Picture p=randomPic(301,223),q=randomPic(145,148),a=randomPic(137,170),bad{};
    std::vector<const Picture*> refs{&p,nullptr,&q,&a};
    auto copy=compose(301,223,{{0,0,0,301,223}},refs);
    assert(copy.rgb==p.rgb);
    auto layers=discover(copy,refs);
    assert(layers.size()==1 && layers.front().parent==0);
    auto larger=compose(602,446,{{0,0,0,602,446}},refs);
    layers=discover(larger,refs);
    assert(layers.size()==1 && layers.front().parent==0);
    auto row=compose(548,223,{{0,0,0,301,223},{2,330,0,218,223}},refs);
    layers=discover(row,refs);
    assert(layers.size()==2 && layers[1].parent==2 && layers[1].x==330);
    assert(compose(row.w,row.h,layers,refs).rgb==row.rgb);

    // Independent Q22 reference calculated with book/predict.py _taps(128).
    Picture pattern{128,128,Bytes(128*128*3)};
    for (size_t i=0;i<pattern.rgb.size();++i) pattern.rgb[i]=uint8_t(i*41+i/11*151);
    auto resampled=compose(141,141,{{0,0,0,141,141}},{&pattern});
    uint64_t check=0;
    for (auto b:resampled.rgb) check=257*check+b;
    assert(check==0x263b7096d2f7904bull);

    // Three cropped rectangles with offsets not divisible by the tile side.
    auto original=mosaic(240,160,{{0,3,7,0,0,96,160},{2,1,5,96,0,144,80},
                                  {0,49,138,96,80,144,80}},refs);
    auto records=lookup(original,refs);
    assert(records.size()==3 && original.rgb==mosaic(240,160,records,refs).rgb);
    for (int loop=0;loop<100;++loop) {
        uint32_t w=32+rng()%90,h=32+rng()%90;
        auto t=randomPic(w,h);
        uint32_t dx=rng()%(p.w-w+1),dy=rng()%(p.h-h+1);
        for (uint32_t j=0;j<h;++j)
            std::copy_n(p.rgb.data()+((j+dy)*p.w+dx)*3,3*w,t.rgb.data()+j*3*w);
        if (loop%2) t.rgb[rng()%t.rgb.size()]^=91;
        auto tiles=lookup(t,refs);
        assert(!tiles.empty());
        auto restored=mosaic(w,h,tiles,refs);
        for (const auto& r:tiles)
            for (uint32_t j=0;j<r.h;++j) {
                auto offset=((r.y+j)*w+r.x)*3;
                assert(std::equal(t.rgb.begin()+offset,t.rgb.begin()+offset+3*r.w,
                                  restored.rgb.begin()+offset));
            }
        if (!(loop%2)) assert(t.rgb==restored.rgb);
    }
    // Exercise large coprime dimensions and singleton axes.
    auto edge=randomPic(16385,1);
    assert(compose(32768,1,{{0,0,0,32768,1}},{&edge}).rgb.size()==32768*3);
    Picture one{1,1,{111,22,33}};
    assert(compose(2,2,{{0,0,0,2,2}},{&one}).rgb==Bytes({111,22,33,111,22,33,111,22,33,111,22,33}));
    assert(mosaic(1,1,{},refs).rgb==Bytes(3,0));
    rejects([&]{compose(0,1,{},refs);});
    rejects([&]{compose(1,1,{{1,0,0,1,1}},refs);});
    rejects([&]{compose(1,1,{{2,0,0,1,1}},refs);});
    rejects([&]{compose(1,1,{{3,0,0,~0u,1}},refs);});
    rejects([&]{compose(800,800,{{0,0,0,800,800}},refs);});
    rejects([&]{compose(400,400,std::vector<Layer>(257),refs);});
    rejects([&]{discover(bad,refs);});
    rejects([&]{lookup(bad,refs);});
    rejects([&]{mosaic(100,100,{{0,2,7,0,0,2,2},{0,3,5,1,1,2,2}},refs);});
    rejects([&]{mosaic(100,100,{{0,~0u,7,0,0,2,2}},refs);});
    rejects([&]{mosaic(100,100,{{0,2,7,0,0,0,2}},refs);});
    rejects([&]{mosaic(100,100,{{1,2,7,0,0,2,2}},refs);});
    rejects([&]{mosaic(100,100,{{4,2,7,0,0,2,2}},refs);});
    rejects([&]{mosaic(100,100,std::vector<Tile>(32769),refs);});
    rejects([&]{mosaic(65535,65535,{},refs);});
    // Regression: discover() must never return a scaled strip layout whose
    // resize coefficient work exceeds compose()'s 2,000,000 budget.
    {
        Picture tallSrc=randomPic(1,10000);
        auto scaledStrip=compose(2,16384,{{0,0,0,2,16384}},{&tallSrc});
        Picture tallTarget{246,16384,Bytes(246u*16384u*3u)};
        for (uint32_t y=0;y<16384;++y)
            for (uint32_t rep=0;rep<123;++rep)
                std::memcpy(tallTarget.rgb.data()+(size_t(y)*246+rep*2)*3,
                            scaledStrip.rgb.data()+size_t(y)*2*3,6);
        auto discovered=discover(tallTarget,{&tallSrc});
        assert(discovered.empty());
    }
    std::cout<<"Layer and tile checks passed.\n";
}
