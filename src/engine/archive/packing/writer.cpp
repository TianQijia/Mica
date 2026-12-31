// Prepare independent inputs in parallel, then commit them in index order.
#include "writer.hpp"
#include "../container/progress.hpp"
#include "../container/work_queue.hpp"
#include "../../common/codec_progress.hpp"
#include "../../image/services/pixel_codec.hpp"
#include <algorithm>
#include <future>
#include <set>
#include <utility>

namespace shp {
Writer::Writer(const fs::path& path,Options opts):out(path),opt(opts){
    out.write((const uint8_t*)magic,8);
}

void Writer::run(const vector<Input>& files){
    // Preserve topology and deterministic commit order. Only image
    // preparation runs ahead, bounded by both count and estimated bytes.
    std::map<size_t,std::future<Loaded>> tasks;
    // Keep producer cores supplied even if the oldest file takes longer.
    // The queue can hold more than one task per worker, but its completed
    // and pending results share a single byte reservation until commit.
    ParallelWork preparationPool(opt.jobs);
    const unsigned window=opt.jobs==1?1:2*opt.jobs;
    const unsigned forceWidth=(!opt.layers&&!opt.dict&&!opt.gpu)?opt.jobs:std::min(opt.jobs,3u);
    // Keep small inputs pipelined while bounding queue growth independently
    // of jobs. Independent packs have no decoded reference FIFO and can
    // use more of that space for overlapping full-frame work.
    const u64 queueLimit=(opt.layers||opt.dict?96:192)*MiB;
    u64 inflight=0,queued=0;
    size_t next=0;
    for(size_t i=0;i<files.size();i++){
        const auto& f=files[i];Entry e=f.row;
        if(e.type!=Dir)progress.step(i,e.name,"准备打包",.001);
        if(f.area){
            next=std::max(next,i);
            while(next<files.size()&&tasks.size()<window){
                auto j=next;auto& more=files[j];
                if(!more.area){++next;continue;}
                u64 work=more.reservation();
                const auto budget=shlimit::budgetBytes();
                // Admit one oversize item alone so the head always advances.
                // Charge finished futures until the owner takes their data.
                const auto queueBudget=std::min(queueLimit,budget/8);
                if(!tasks.empty()&&(!more.knownArea||!files[i].knownArea||
                   queued+more.queueBytes()>queueBudget||
                   inflight+work+cache.used+jpegBytes>budget||
                   (opt.forceShc&&tasks.size()>=forceWidth)))break;
                if(tasks.empty()&&more.knownArea&&work<=budget)fitCaches(work,budget);
                inflight+=work;queued+=more.queueBytes();
                auto task=std::make_shared<std::packaged_task<Loaded()>>([&files,j,this]{
                    codecThreadCap=perFileThreads(opt.jobs);
                    auto a=preparePicture(files[j],j,opt.forceShc);
                    // The explicit independent CPU mode requires no
                    // prior-entry decision or shared GPU/trial state.
                    // Do the complete encode and its exact pixel readback
                    // here, but keep cost comparisons and commits ordered.
                    auto mode=opt.codec;
                    if(mode==shmode::Auto&&opt.forceShc&&!opt.gpu)mode=shmode::Fusion;
                    bool adaptive=false;
                    if(mode==shmode::Auto&&!opt.gpu&&!opt.maximum&&!opt.forceShc&&!opt.layers&&!opt.dict&&
                       a.p&&(a.extended||!a.recipe.empty())){
                        // Use only classes already calibrated by the
                        // ordered owner, not timing races among workers.
                        std::lock_guard<std::mutex> lock(winnerGate);
                        auto winner=winners.find(balancedKey(*a.p,a.extended?0:a.recipe[0],false));
                        if(winner!=winners.end()){mode=winner->second;adaptive=true;}
                    }
                    if(opt.jobs>1&&!opt.maximum&&!opt.layers&&!opt.dict&&a.p&&!files[j].native&&
                       (a.extended||!a.recipe.empty())&&mode!=shmode::Auto&&
                       !shmode::get(mode).gpu()&&!shmode::get(mode).trained()&&!shpixel::neural(mode)){
                        codecThreadCap=perFileThreads(opt.jobs);
                        const auto& name=files[j].row.name;
                        progress.step(j,name,"并行编码 SHC",.64);
                        CodecProgress hook([&](const char* stage,double f){
                            progress.step(j,name,stage,.64+.24*f);
                        });
                        auto verified=[&](PixelMode m){
                            auto result=encode(*a.p,m);
                            if(!result.empty()){
                                Picture decoded;
                                require(readImage(result,decoded)&&decoded.rgb==a.p->rgb,"SHC 像素回读失败");
                            }
                            return result;
                        };
                        a.preencoded=verified(mode);
                        // The calibrated Balanced path uses the same
                        // Fusion fallback and exact candidate comparison.
                        if(adaptive&&mode!=shmode::Fusion&&(a.preencoded.empty()||a.preencoded.size()>=files[j].row.size)){
                            auto fallback=verified(shmode::Fusion);
                            if(!fallback.empty()&&(a.preencoded.empty()||fallback.size()<a.preencoded.size()))a.preencoded.swap(fallback);
                        }
                        a.encodingPrepared=true;
                        a.w=a.p->w;a.h=a.p->h;a.pixelHash=sha(a.p->rgb);
                        if(a.extended&&!a.preencoded.empty()){
                            Entry frame=files[j].row;
                            frame.type=Extended;frame.w=a.w;frame.h=a.h;
                            a.preencoded=extendedFrame(a,frame,std::move(a.preencoded),j);
                        }
                        // Release pixel canvases before waiting for ordered
                        // commit. The worker prepares the candidate block
                        // hashes as well as the source fallback plan.
                        a.p.reset();Bytes().swap(a.alpha);a.independentPrepared=true;
                        for(size_t i=0;i<a.preencoded.size();i+=blockCap){
                            const size_t n=std::min(a.preencoded.size()-i,blockCap);
                            a.encodedParts.push_back({sha(a.preencoded.data()+i,n),i,n,{}});
                        }
                    }
                    if(opt.jobs>1&&!a.stream){
                        a.fileHash=sha(a.file);a.hasFileHash=true;
                        // This is the same ordinary Zstd probe and level as
                        // the serial fallback, not a lossy size heuristic.
                        // GPU and maximum-mode trial accounting stay on the
                        // owner. Native SHC files are stored without Zstd.
                        if(!opt.maximum&&!opt.forceShc&&!opt.gpuZstd&&!files[j].native){
                            std::set<Hash> seen;
                            for(size_t i=0;i<a.file.size();i+=blockCap){
                                const size_t n=std::min(a.file.size()-i,blockCap);
                                const auto key=sha(a.file.data()+i,n);
                                const bool fresh=seen.insert(key).second;
                                Bytes z;
                                if(fresh)z=compressed(Bytes(a.file.data()+i,a.file.data()+i+n),true,true);
                                a.ordinary.push_back({key,i,n,std::move(z)});
                            }
                            a.hasOrdinary=true;
                        }
                    }
                    return a;
                });
                tasks.emplace(j,task->get_future());
                preparationPool.submit(std::min(work,budget),budget,window,[task]{(*task)();});
                ++next;
            }
            auto a=tasks.at(i).get();tasks.erase(i);
            inflight-=f.reservation();queued-=f.queueBytes();
            if(!a.p&&!a.independentPrepared&&!a.retain&&a.packedJpeg.empty()){
                ++kept;
                if(notes.size()<8)notes.push_back(e.name+" · "+a.reason);
            }
            if(a.stream)plain(e,f.file,false);
            else picture(e,a,inflight);
            if(e.image()||e.type==Jpeg||e.type==JpegGrid||e.type==Extended)++encodedImages;
        }else if(e.type!=Dir){
            if(f.recognized)++kept;
            plain(e,f.file);
        }
        if(e.type!=Dir)progress.step(i,e.name,"已打包",1.0);
        original+=e.size;rows.push_back(std::move(e));
    }
    preparationPool.wait();
    finish();out.finish();
}

void Writer::finish(){
    progress.phase(94,"写入目录索引");
    auto b=serialize();auto z=compressBlock(b,9);require(z.size()<=indexCap);
    Index validation;validation.parse(b,offset);
    out.write(z);Bytes last;wide(last,z.size());wide(last,b.size());append(last,sha(z));
    out.write(last);out.write((const uint8_t*)tail,8);packed=offset+z.size()+footer;
}

EncodingReport Writer::takeReport(){
    return {std::move(notes),spent,gpuTime,gpuDiffs,gpuFits,zstdTrials,zstdWins};
}
}
