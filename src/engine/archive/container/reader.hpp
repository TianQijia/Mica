#pragma once
#include "catalog.hpp"
#include "index.hpp"
#include "picture_cache.hpp"
#include "../../common/file_io.hpp"
#include <fstream>
#include <map>
#include <memory>
#include <mutex>

namespace shp {
using shfile::Output;
struct Archive:Index{
    std::ifstream in;
    std::mutex readGate;
    Cache cache;
    struct Dependency{
        std::shared_ptr<Picture> image;
        vector<u32> release;
    };
    using Plan=std::map<u32,Dependency>;

    explicit Archive(const fs::path &p);
    Bytes block(u32 id);
    Bytes payload(const Entry& e);
    std::shared_ptr<Picture> reconstruct(const Entry& e,const Plan& plan);
    std::shared_ptr<Picture> pixels(u32 id);
    void extract(u32 id,Output* output,bool independent=false,unsigned blockWidth=1);
    size_t unpack(fs::path destination,string selection,unsigned jobs,bool nested=false);

    string kind(const Entry& e)const;
    Bytes peek(const Entry& e,u64 pos,size_t want);
    Details describe(const Entry& e);
};
}
