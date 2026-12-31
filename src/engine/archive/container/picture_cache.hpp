#pragma once
#include "index.hpp"
#include <algorithm>
#include <deque>
#include <map>
#include <memory>

namespace shp {
struct Cache{
    std::map<u32,std::shared_ptr<Picture>> images;
    std::deque<u32> fifo;
    size_t used=0;
    void drop(u32 i){
        auto it=images.find(i);
        if(it==images.end())return;
        used-=it->second->rgb.size();images.erase(it);
        fifo.erase(std::remove(fifo.begin(),fifo.end(),i),fifo.end());
    }
    void keep(u32 i,std::shared_ptr<Picture> p){
        if(p->rgb.size()>cacheCap)return;
        if(!images.emplace(i,p).second)return;
        fifo.push_back(i);used+=p->rgb.size();
        trim(cacheCap);
    }
    void trim(size_t limit){
        while(used>limit||fifo.size()>256){
            u32 drop=fifo.front();fifo.pop_front();used-=images.at(drop)->rgb.size();images.erase(drop);
        }
    }
};
}
