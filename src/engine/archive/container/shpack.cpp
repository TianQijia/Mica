// SHPACK1 operations coordinate scanning, verified writes and publication.
// On-disk records, image choices and reconstruction live in separate modules.
#include "shpack.hpp"
#include "image_records.hpp"
#include "../formats/formats.hpp"
#include "../../image/input/convert.hpp"
#include "progress.hpp"
#include "reader.hpp"
#include "work_queue.hpp"
#include "../packing/writer.hpp"
#include <algorithm>
#include <atomic>
#include <set>
#include <utility>

namespace shp {
using shfile::Stage;
Progress progress;

static void checkJobs(unsigned jobs){
    if(!jobs||jobs>shjobs::limit)fail("请输入 1 到 "+std::to_string(shjobs::limit)+" 的整数");
}

PackReport pack(fs::path dest,vector<fs::path> sources,Options opts){
    const auto jobs=opts.jobs;
    checkJobs(jobs);
    require(!sources.empty(),"未指定来源");
    progress.phase(0,"扫描目录");
    vector<Input> files;
    for(auto& p:sources){
        p=shfile::absolutePath(p);
        if(p.filename().empty()&&p!=p.root_path())p=p.parent_path();
        require(p!=p.root_path(),"请指定实际的文件夹");
        p=shfile::inputPath(p);
        string name=(sources.size()==1&&fs::is_directory(fs::symlink_status(p)))?"":p.filename().u8string();
        scan(p,name,files,opts);
    }
    std::set<string> names;
    for(auto& f:files)require(names.insert(f.row.name).second,"同级重名："+f.row.name);
    std::sort(files.begin(),files.end(),[](const Input& a,const Input& b){
        if(a.row.type!=b.row.type)return a.row.type<b.row.type;
        if(a.area!=b.area)return a.area<b.area;
        return a.row.name<b.row.name;
    });
    progress.reserve(files.size(),93);
    for(size_t id=0;id<files.size();id++)
        if(files[id].row.type!=Dir)progress.add(id,files[id].weight());
    progress.phase(1,opts.fast?"极致快速":opts.maximum?"极致压图":"打包文件");
    Stage stage(dest);auto file=stage.dir/"bundle";
    Writer w(file,opts);w.run(files);
    Archive check(file);
    require(check.rows.size()==files.size()&&check.original==w.original,"归档索引回读失败");
    progress.phase(95,"校验数据块");
    if(jobs>1&&check.blocks.size()>1&&shlimit::budgetBytes()>=4*blockCap){
        // The packed block table is immutable. The read lock only protects
        // seek/read; SHA-256 and Zstd validation run on separate cores.
        std::atomic<size_t> done{0};
        ParallelWork checks(jobs);
        const u64 budget=shlimit::budgetBytes();
        const size_t stride=std::max<size_t>(1,check.blocks.size()/4);
        for(u32 i=0;i<check.blocks.size();++i)checks.submit(4*blockCap,budget,jobs,[&,i,stride]{
            check.block(i);
            const auto n=++done;
            if(n%stride==0)progress.phase(95+int(n*4/check.blocks.size()),"校验数据块");
        });
        checks.wait();
    }else{
        int last=95;
        for(u32 i=0;i<check.blocks.size();i++){
            check.block(i);
            int pc=95+int((i+1)*4/check.blocks.size());
            if(pc!=last){progress.phase(pc,"校验数据块");last=pc;}
        }
    }
    check.in.close(); // Windows cannot rename an open std::ifstream.
    stage.commit(file);
    progress.phase(100,"打包完成");
    PackReport report{w.takeReport(),w.original,w.packed,files.size(),
                      w.encodedImages,w.smallerPlain,w.kept,{}};
    if(!opts.fast){
        for(const auto& entry:w.rows)if(entry.image()&&!entry.composite())
            ++report.codecs[tagFor(entry.type)];
    }
    return report;
}

// Rewrite in topological order without extracting a directory or touching
// source paths. Unchanged frames stay compressed, sharing their original
// block mapping. Verify the chosen output with the ordinary decoder.
OptimizeReport optimize(const fs::path& source,const fs::path& dest,Options opts){
    checkJobs(opts.jobs);
    progress.phase(0,"读取原包");
    Archive old(source);
    Stage stage(dest);
    auto file=stage.dir/"bundle";
    Writer w(file,opts);
    vector<u32> remap(old.blocks.size(),UINT32_MAX);
    vector<unsigned> use(old.blocks.size());
    vector<bool> parent(old.rows.size(),false);
    progress.interval(0,53);
    progress.reserve(old.rows.size(),93);
    for(u32 i=0;i<old.rows.size();++i){
        const auto& e=old.rows[i];
        for(auto id:e.ids)++use[id];
        if(e.type==Alias)parent.at(e.link)=true;
        for(auto& layer:e.layers)parent.at(layer.parent)=true;
        if(e.type!=Dir)progress.add(i,double(e.size)*(e.type==Extended?8.:1.));
    }
    size_t improved=0;
    auto retain=[&](Entry& e){
        e.stored=0;
        for(auto& id:e.ids){
            const auto& b=old.blocks[id];
            auto& newId=remap[id];
            if(newId==UINT32_MAX){
                old.in.seekg(b.offset);
                auto bytes=readN(old.in,b.packed);
                require(sha(bytes)==b.hash,"原包数据块损坏："+e.name);
                if(e.type==Plain&&b.size>=256){
                    // Repack ordinary blocks only when we can improve them.
                    auto raw=b.size==b.packed?bytes:inflateBlock(bytes,b.size);
                    auto z=w.compressed(raw,true,true);
                    if(!z.empty()&&z.size()<bytes.size())bytes.swap(z);
                }
                newId=u32(w.blocks.size());
                w.blocks.push_back({w.offset,b.size,u32(bytes.size()),sha(bytes)});
                w.out.write(bytes);w.offset+=bytes.size();e.stored+=bytes.size();
            }
            id=newId;
        }
    };
    for(u32 i=0;i<old.rows.size();++i){
        const auto& orig=old.rows[i];
        Entry e=orig;
        if(e.type!=Dir)progress.step(i,e.name,"检查已有数据",.01);
        bool replaced=false;
        bool independent=!parent[i]&&std::all_of(e.ids.begin(),e.ids.end(),[&](u32 id){return use[id]==1;});
        const bool oversized=orig.stored>orig.size;
        const bool plainImage=orig.type==Plain&&orig.size>=25&&orig.size<=imageCap&&
                              canConvert(e.name)&&shlimit::pixelLimit(orig.size)>0;
        // Only replace independent RGB streams with a byte-exact source
        // recipe. Re-encoding a native .shc would change its original bytes.
        const bool manual=opts.codec!=shmode::Auto;
        if(independent&&!e.recipe.empty()&&e.image()&&!e.composite()&&!oversized&&
           (manual||w.canTry())){
            auto p=old.pixels(i);
            auto data=w.chooseShc(*p,e,e.recipe[0]);
            if(!data.empty()&&data.size()<e.stored){
                e.type=rootKind(data);e.ids.clear();e.stored=0;w.payload(e,data,false);replaced=true;
            }
        }
        // The optional second pass may reuse a healthy independent SHC
        // stream as the baseline; only profitable cross-picture candidates
        // are committed. Existing dependency and alias targets remain safe.
        const bool crossRoot=opts.crossImage&&orig.image()&&!orig.composite()&&!orig.recipe.empty()&&
            shlimit::estimate(u64(orig.w)*orig.h,orig.size)<=shlimit::budgetBytes();
        if(independent&&!replaced&&((orig.type==Extended&&(oversized||!opts.fast))||
            (!opts.fast&&plainImage)||(oversized&&(orig.type==Jpeg||orig.image()))||crossRoot)){
            if(crossRoot)w.fitCaches(shlimit::estimate(u64(orig.w)*orig.h,orig.size),shlimit::budgetBytes());
            Bytes raw;
            if(orig.type==Extended){
                checkMemory(orig.w,orig.h,orig.size);
                raw=readExtended(old.payload(orig),orig);
            }
            else if(orig.type==Plain)raw=old.payload(orig);
            else if(orig.type==Jpeg)raw=readJpg(old.payload(orig),orig);
            else if(!orig.recipe.empty()){
                auto pixels=old.pixels(i);
                raw=orig.recipe[0]=='B'?bmpRestore(*pixels,orig.recipe):restore(*pixels,orig.recipe);
            }
            if(!raw.empty()){
                require(raw.size()==orig.size&&sha(raw)==orig.hash,"原文件字节校验失败："+e.name);
                Entry candidate;
                candidate.name=e.name;candidate.mode=e.mode;candidate.size=e.size;candidate.hash=e.hash;
                const auto start=w.offset;
                const auto count=w.blocks.size();
                if(opts.fast)w.payload(candidate,raw,true);
                else{
                    Input f;f.row=candidate;f.jpeg=raw.size()>3&&raw[0]==255&&raw[1]==216&&raw[2]==255;
                    Loaded a;
                    if(crossRoot){
                        a.file=std::move(raw);a.recipe=orig.recipe;a.p=old.pixels(i);
                        a.preencoded=old.payload(orig);a.encodingPrepared=true;
                        old.cache.trim(0);
                    }else a=loadPic(f,i,false,std::move(raw));
                    if(!a.reason.empty()&&w.notes.size()<8)w.notes.push_back(e.name+" · "+a.reason);
                    w.picture(candidate,a);
                }
                // Roll back an unprofitable trial before anything else can
                // reference it. Previous entries and their IDs never move.
                auto cost=[](const Entry& x)->u64{
                    return x.stored+44*x.ids.size()+(x.image()?48+x.recipe.size():0)+
                        x.layers.size()*(x.type==Tiles?28:20);
                };
                if(cost(candidate)<cost(orig)&&(!crossRoot||candidate.composite())){
                    e=std::move(candidate);replaced=true;
                }else{
                    if(w.offset!=start){
                        w.out.truncate(start);
                        w.offset=start;
                    }
                    w.blocks.resize(count);
                    for(auto it=w.chunks.begin();it!=w.chunks.end();)
                        if(it->second>=count)it=w.chunks.erase(it);else ++it;
                    w.cache.drop(i);
                    if(!w.jpegCache.empty()&&w.jpegCache.back().id==i){
                        w.jpegBytes-=w.jpegCache.back().file.size();w.jpegCache.pop_back();
                    }
                    auto it=w.whole.find(orig.hash);
                    if(it!=w.whole.end()&&it->second==i)w.whole.erase(it);
                }
            }
        }
        if(!replaced)retain(e);
        if(opts.crossImage&&e.image()&&!w.cache.images.count(i)){
            // A retained picture is still a valid parent for later images.
            // Keep shared immutable pixels only within the bounded cache.
            const auto budget=shlimit::budgetBytes();
            const auto reserve=shlimit::estimate(u64(orig.w)*orig.h,orig.size);
            if(orig.image()&&reserve<=budget&&u64(orig.w)*orig.h*3<=cacheCap){
                w.fitCaches(reserve,budget);
                old.cache.trim(0);
                auto image=old.pixels(i);
                old.cache.trim(0);
                w.cache.keep(i,std::move(image));
            }
        }
        if(e.stored<orig.stored)++improved;
        if(e.type!=Dir)progress.step(i,e.name,"完成条目优化",1.);
        w.original+=e.size;w.rows.push_back(std::move(e));
    }
    w.finish();
    // Compare physical file lengths including compressed index and footer.
    // A no-gain run returns an exact copy of the old archive.
    if(w.packed>=old.packed){
        progress.phase(98,"保留原包数据");
        // Keep the same exclusive handle throughout the no-gain rollback.
        w.out.truncate(0);
        old.in.clear();old.in.seekg(0);
        for(u64 pos=0;pos<old.packed;pos+=blockCap)
            w.out.write(readN(old.in,std::min<u64>(old.packed-pos,blockCap)));
        improved=0;
    }
    w.out.finish();
    progress.interval(53,99);
    progress.phase(0,"校验优化结果");
    Archive check(file);
    require(check.packed<=old.packed&&check.rows.size()==old.rows.size()&&check.original==old.original,
        "优化包目录或长度异常");
    for(size_t i=0;i<check.rows.size();++i){
        const auto& a=old.rows[i];const auto& b=check.rows[i];
        require(a.name==b.name&&a.size==b.size&&a.hash==b.hash&&a.mode==b.mode&&
                (a.type==Dir)==(b.type==Dir),"优化前后文件清单不一致");
    }
    check.unpack("","",opts.jobs,true);
    check.in.close();
    stage.commit(file);
    progress.interval(0,100);
    progress.phase(100,"优化并校验完成");
    return {w.takeReport(),old.packed,check.packed,improved};
}

size_t unpack(const fs::path& source,const fs::path& destination,const string& selection,unsigned jobs){
    checkJobs(jobs);
    require(!destination.empty(),"输出目录或条目不能为空");
    return Archive(source).unpack(destination,selection,jobs);
}

size_t verify(const fs::path& source,unsigned jobs){
    checkJobs(jobs);
    return Archive(source).unpack("","",jobs);
}
}
