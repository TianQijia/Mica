#pragma once
// Compare verified encodings of the same RGB samples. Only timing among
// candidates within 2% of the smallest is allowed to change the winner.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace shchoice {
struct Cost {
    size_t bytes;
    double ms;
};
inline size_t best(const std::vector<Cost>& results) {
    const auto smallest=std::min_element(results.begin(),results.end(),
        [](const Cost& a,const Cost& b){return a.bytes<b.bytes;});
    if(smallest==results.end())return 0;
    const auto limit=smallest->bytes+smallest->bytes/50;
    size_t winner=size_t(smallest-results.begin());
    for(size_t i=0;i<results.size();++i)
        if(results[i].bytes<=limit && results[i].ms<results[winner].ms)winner=i;
    return winner;
}

// Preserve local gradients and edges. Four windows avoid relying on a
// uniform centre or border. Small inputs can reuse the winning encoding.
struct Sample {
    uint32_t w,h;
    std::vector<uint8_t> storage;
    const uint8_t* data;
    Sample(const Sample&)=delete;
    Sample& operator=(const Sample&)=delete;
    bool whole()const{return storage.empty();}
    Sample(uint32_t width,uint32_t height,const uint8_t* rgb):w(width),h(height),data(rgb){
        constexpr uint32_t area=256*256;
        if(uint64_t(w)*h<=area)return;
        w=std::min(width,area/std::min(256u,height));
        h=std::min(height,area/w);
        storage.resize(size_t(w)*h*3);
        for(uint32_t y=0;y<h;++y){
            const auto sy=y+(height-h)*(y<h/2?1:3)/4;
            for(uint32_t x:{0u,w/2}){
                const auto sx=x+(width-w)*(x?3:1)/4;
                const auto n=x?w-x:w/2;
                std::memcpy(storage.data()+3*(size_t(y)*w+x),rgb+3*(size_t(sy)*width+sx),3*n);
            }
        }
        data=storage.data();
    }
};
}
