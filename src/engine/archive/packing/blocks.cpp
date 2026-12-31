// Compression, deduplication and storage accounting for ordinary and image payloads.
#include "writer.hpp"
#include "../container/progress.hpp"
#if defined(SHP_ZSTD_METAL) || defined(SHP_ZSTD_D3D11)
#include "../../gpu/common/gpu_zstd.hpp"
#endif
#include <algorithm>
#include <fstream>
#include <future>
#include <set>
#include <utility>

namespace shp {
Bytes Writer::compressed(const Bytes& in,bool ordinary,bool tryCompress){
    Bytes z;
    if(tryCompress&&in.size()>=24){
        bool attempt=true;
        if(ordinary&&in.size()>=256*1024){
            // Sample three regions to avoid recompressing large media.
            Bytes probe;
            for(size_t p:{size_t(0),in.size()/2-4096,in.size()-8192})
                probe.insert(probe.end(),in.begin()+p,in.begin()+p+8192);
            attempt=compressBlock(probe,1).size()+64<probe.size();
        }
        if(attempt){
            const int level=opt.fast?1:6;
            z=compressBlock(in,level);
            if(canTry()&&in.size()>=4096&&z.size()<in.size()){
                auto other=extra([&]{return compressBlock(in,15);});
                if(other.size()<z.size())z.swap(other);
            }
#if defined(SHP_ZSTD_METAL) || defined(SHP_ZSTD_D3D11)
            // Opt-in comparison only. Keep ordinary blocks compatible with
            // every CPU reader and do not pay for a second pass by default.
            if(ordinary&&opt.gpuZstd&&in.size()>=256*1024){
                Bytes gpu;
                if(gpuZstd(in,gpu,level)){
                    ++zstdTrials;
                    if(gpu.size()<z.size()&&gpu.size()<in.size()){
                        z.swap(gpu);++zstdWins;
                    }
                }
            }
#endif
        }
    }
    if(z.size()>=in.size())return {};
    return z;
}

void Writer::commitChunk(Entry& e,const Hash& h,const uint8_t* p,size_t len,const Bytes& z){
    auto [it,fresh]=chunks.emplace(h,u32(blocks.size()));e.ids.push_back(it->second);
    if(!fresh)return;
    require(blocks.size()<indexCap/40,"块表太大");
    const size_t stored=z.empty()?len:z.size();
    blocks.push_back({offset,u32(len),u32(stored),z.empty()?h:sha(z)});
    out.write(z.empty()?p:z.data(),stored);
    offset+=stored;e.stored+=stored;
}

void Writer::chunk(Entry& e,const Bytes& in,bool compress){
    Hash h=sha(in);
    auto it=chunks.find(h);
    if(it!=chunks.end()){e.ids.push_back(it->second);return;}
    commitChunk(e,h,in.data(),in.size(),compressed(in,e.type==Plain,compress));
}

void Writer::payload(Entry& e,const Bytes& data,bool compress){
    for(size_t i=0;i<data.size();i+=blockCap)
        chunk(e,Bytes(data.begin()+i,data.begin()+std::min(data.size(),i+blockCap)),compress);
}

Writer::Plan Writer::plan(const Bytes& data,bool ordinary,bool compress,vector<PreparedPart>* prepared){
    Plan result;
    std::set<Hash> fresh;
    for(size_t i=0;i<data.size();i+=blockCap){
        const size_t n=std::min(data.size()-i,blockCap);
        auto* ready=prepared?&prepared->at(i/blockCap):nullptr;
        auto key=ready?ready->key:sha(data.data()+i,n);
        Bytes z;
        result.cost+=4;
        if(!chunks.count(key)&&fresh.insert(key).second){
            z=ready?std::move(ready->z):compressed(Bytes(data.data()+i,data.data()+i+n),ordinary,compress);
            size_t size=z.empty()?n:z.size();
            result.body+=size;
            result.cost+=size+40;
        }
        result.parts.push_back({key,i,n,std::move(z)});
    }
    return result;
}

void Writer::commitPlan(Entry& e,const Bytes& data,const Plan& chosen){
    for(const auto& part:chosen.parts)
        commitChunk(e,part.key,data.data()+part.start,part.length,part.z);
}

void Writer::plainInstead(Entry& e,const Bytes& orig,const Plan& base){
    e.type=Plain;e.w=e.h=e.depth=0;e.layers.clear();e.recipe.clear();e.pixels={};
    ++smallerPlain;
    commitPlan(e,orig,base);
}

bool Writer::selectPayload(Entry& e,const Bytes& data,bool compress,const Bytes& orig,vector<PreparedPart>* prepared,
                   vector<PreparedPart>* encoded){
    if(opt.forceShc||&data==&orig){
        if(encoded){auto candidate=plan(data,false,compress,encoded);commitPlan(e,data,candidate);}
        else payload(e,data,compress);
        return true;
    }
    auto base=plan(orig,true,true,prepared);
    // Bound the effective storage, even for precompressed data whose
    // correction frame is effectively another copy of the source.
    if(!compress&&data.size()>orig.size()){
        plainInstead(e,orig,base);return false;
    }
    auto image=plan(data,false,compress,encoded);
    u64 extra=e.image()?48+e.recipe.size()+e.layers.size()*(e.type==Tiles?28:20)
                        :e.type==JpegGrid?44:8;
    if(image.body>e.size||image.cost+extra>=base.cost){
        plainInstead(e,orig,base);return false;
    }
    commitPlan(e,data,image);return true;
}

bool Writer::duplicate(Entry &e){
    auto pair=whole.emplace(e.hash,u32(rows.size()));
    if(pair.second)return false;
    require(rows[pair.first->second].size==e.size,"文件摘要异常");
    e.type=Alias;e.link=pair.first->second;e.ids.clear();return true;
}

void Writer::plain(Entry& e,const fs::path& p,bool parallel){
    std::ifstream input(shfile::inputPath(p),std::ios::binary);require(bool(input),"文件无法读取："+p.u8string());SHA h;
    // Stream independent 2 MiB Zstd jobs even for a single large
    // ordinary file. Only one ordered owner hashes the whole file,
    // resolves deduplication and modifies the archive. The budget also
    // includes raw, compressed and Zstd scratch bytes for every job.
    constexpr u64 reservation=32*MiB;
    const unsigned width=unsigned(std::min<u64>(opt.jobs,shlimit::budgetBytes()/reservation));
    if(parallel&&width>1&&!opt.maximum&&!opt.gpuZstd&&e.size>blockCap){
        struct Pending{Hash key;Bytes data;std::future<Bytes> compressed;};
        std::deque<Pending> queue;
        std::set<Hash> scheduled;
        auto drain=[&]{
            auto& item=queue.front();
            Bytes z=item.compressed.valid()?item.compressed.get():Bytes{};
            commitChunk(e,item.key,item.data.data(),item.data.size(),z);
            scheduled.erase(item.key);queue.pop_front();
        };
        for(u64 pos=0;pos<e.size;){
            if(queue.size()>=width)drain();
            Bytes b=readN(input,std::min<u64>(blockCap,e.size-pos));h.add(b);pos+=b.size();
            auto key=sha(b);
            queue.push_back({key,std::move(b),{}});
            auto& item=queue.back();
            if(!chunks.count(key)&&scheduled.insert(key).second){
                const Bytes* data=&item.data; // deque preserves references until drained
                item.compressed=std::async(std::launch::async,[this,data]{return compressed(*data,true,true);});
            }
            progress.step(rows.size(),e.name,"并行压缩数据块",.96*double(pos)/double(e.size));
        }
        while(!queue.empty())drain();
    }else for(u64 pos=0;pos<e.size;){
        Bytes b=readN(input,std::min<u64>(blockCap,e.size-pos));h.add(b);chunk(e,b);pos+=b.size();
        progress.step(rows.size(),e.name,"压缩数据块",.96*double(pos)/double(e.size));
    }
    require(input.peek()==EOF&&!input.bad(),"打包时源文件大小改变");e.hash=h.end();
    duplicate(e);
}
}
