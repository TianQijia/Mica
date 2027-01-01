#include "gsc_batch.hpp"
#include "gsc_viewer.hpp"
#include "viewer_progress.hpp"
#include "gsc_source.hpp"
#include "gsc_common_source.hpp"
#include "bmp_layout.hpp"
#include "../../../archive/container/jobs.hpp"
#include "../../../archive/container/archive_hash.hpp"
#include "../../../common/file_io.hpp"
#include "../../../common/weighted_progress.hpp"
#include <fstream>
#include <mutex>

namespace mica::gsc {
namespace {
namespace fs=std::filesystem;
Bytes read(const batch::Item& item,source::Header* envelope) {
    std::ifstream input(shfile::inputPath(item.source), std::ios::binary | std::ios::ate);
    auto n = input.tellg();
    check(n > 0 && n <= std::streamoff(source::maxStream), "Cannot open GSC1 input or length exceeds 512 MiB");
    check(static_cast<uintmax_t>(n)==item.size,"Batch source changed since enumeration");
    input.seekg(0);
    if (envelope) {
        Byte head[source::headerBytes];
        check(bool(input.read(reinterpret_cast<char*>(head),sizeof(head))),"Truncated GSC1 batch source");
        *envelope=source::Header::read(head,sizeof(head),size_t(n));
    }
    Bytes data(envelope?envelope->payload:static_cast<size_t>(n));
    check(bool(input.read(reinterpret_cast<char*>(data.data()), data.size())) && input.peek() == EOF,
          "GSC1 input changed during reading");
    return data;
}

void checkSourceType(const batch::Item& item,const source::Header& h) {
    const auto ext=batch::fold(item.relative.extension().u8string());
    const bool compatible=h.sourceMarker==source::imageMarker?
        image_source::matchesExtension(h.format,ext):h.sourceMarker==source::tiffMarker?
        image_source::matchesExtension(image_source::tiff,ext):ext==source::sourceExtension(h);
    check(compatible && std::max(item.size,uintmax_t(h.original))==item.budget && h.rows==item.rows &&
          item.tiff==(h.sourceMarker==source::tiffMarker) &&
          item.cpuOnly==(h.sourceMarker==source::imageMarker || item.tiff || h.method==source::raw),
          "Batch GSC source type or geometry changed");
}
void checkSourceType(const batch::Item& item,const Bytes& stream) {
    checkSourceType(item,source::Header::read(stream.data(),stream.size(),stream.size()));
}

// Retry only an allocation-budget failure. Old scratch from a previous
// image may make a smaller legacy frame fail on an otherwise capable GPU.
template<class Release,class Convert>
Bytes retryPixels(Codec& codec,Release release,Convert convert) {
    Bytes result;
    try {result=convert();}
    catch(const BudgetError&) {release();result=convert();}
    if (!codec.onCpu() && codec.deviceBytes()>codec.limit()-codec.limit()/4) release();
    return result;
}
void releasePixelScratch(Codec& codec) {
    codec.releaseScratch();
}
// Stage the entire output tree on the destination volume. Neither a
// failed image nor a competing writer may publish a partial batch.
BatchResult processBatch(const ReadOptions& task, const fs::path& input, const fs::path& output,
                         bool packing, bool fast, bool pixelsOnly,
                         const std::vector<fs::path>* queue=nullptr) {
    if (task.usage) *task.usage={};
    check(task.jobs && task.jobs<=shjobs::limit,"Invalid GSC1 batch job count");
    const auto jobs=task.jobs;
    const auto selected=task.backend;
    task.report(Phase::scanning);
    auto extension=[&](const fs::directory_entry& entry,batch::Item& item)->std::optional<std::string> {
        const auto originalExt=entry.path().extension().u8string();
        const auto ext=batch::fold(originalExt);
        if(packing){
            if(ext==".png"||(!pixelsOnly&&ext==".bmp"))return ".gsc";
            if(!pixelsOnly&&image_source::supportedExtension(ext))return originalExt+".gsc";
            return std::nullopt;
        }
        if(ext!=".gsc")return std::nullopt;
        std::ifstream in(shfile::inputPath(entry.path()),std::ios::binary);
        Byte head[source::headerBytes]{};
        in.read(reinterpret_cast<char*>(head),sizeof(head));
        const size_t n=size_t(in.gcount());
        if(source::exact(head,n)){
            const auto h=source::Header::read(head,n,item.size);
            item.budget=std::max(item.size,uintmax_t(h.original));
            item.rows=h.rows;
            item.tiff=h.sourceMarker==source::tiffMarker;
            item.cpuOnly=h.sourceMarker==source::imageMarker || item.tiff || h.method==source::raw;
            item.solitary=h.sourceMarker!=source::marker || item.cpuOnly;
            if(h.sourceMarker==source::imageMarker||h.sourceMarker==source::tiffMarker){
                const auto ext=batch::fold(entry.path().stem().extension().u8string());
                const U kind=h.sourceMarker==source::tiffMarker?U(image_source::tiff):h.format;
                if(image_source::matchesExtension(kind,ext))return std::string{}; // remove .gsc
            }
            return source::sourceExtension(h);
        }
        // The compressed length does not bound the exported PNG. Drain
        // in-flight writes before a standalone frame and do not prefetch.
        item.solitary=true;
        item.budget=source::maxBatch+1;
        return ".png";
    };
    std::vector<batch::Item> items;
    if (queue) {
        check(!queue->empty(),"Empty GSC1 image queue");
        std::set<std::string> names;
        for (const auto& path:*queue) {
            task.checkpoint();
            const fs::directory_entry entry(shfile::inputPath(path));
            check(fs::is_regular_file(entry.symlink_status()),"Expected a regular image file");
            batch::Item item{entry.path(),{},entry.file_size()};
            const auto ext=extension(entry,item);
            if (!ext) throw Error("Unsupported image in GSC1 queue: "+path.u8string());
            auto relative=entry.path().filename();
            relative.replace_extension(*ext);
            if (!names.emplace(batch::fold(relative.u8string())).second)
                throw Error("Batch output name collision: "+relative.u8string());
            item.relative=std::move(relative);
            items.push_back(std::move(item));
        }
    } else {
        auto absolute=shfile::absolutePath(input);
        if (absolute.filename().empty() && absolute!=absolute.root_path()) absolute=absolute.parent_path();
        items=batch::plan(shfile::inputPath(absolute),[&](const fs::path& path) {
            task.checkpoint();
            (void)shfile::inputPath(path);
        },extension);
    }
    shfile::Stage stage(output);
    const auto phase=packing?Phase::encoding:Phase::decoding;
    const bool weighted=packing&&!pixelsOnly&&task.onProgress;
    shp::WeightedProgress files;
    if(weighted)files.reset(items.size(),98);
    // Create shared parent directories before any concurrent file opens.
    fs::path lastParent;
    for(size_t i=0;i<items.size();++i){
        task.checkpoint();
        if(weighted)files.include(i,double(items[i].size));
        const auto parent=items[i].relative.parent_path();
        if(!parent.empty()&&parent!=lastParent){
            fs::create_directories(stage.dir/parent);
            lastParent=parent;
        }
    }
    size_t completedItems=0;
    std::array<size_t,6> methods{};
    std::mutex gate;
    task.report(phase,0,items.size());
    // Serialize progress and counts, never the I/O. A budget retry can
    // revisit a PNG checkpoint while another group finishes writing.
    auto step=[&](const batch::Item& item,double fraction,const char* label,std::optional<U> method={}){
        std::lock_guard<std::mutex> lock(gate);
        const int pct=weighted?files.advance(size_t(&item-items.data()),fraction):0;
        if(pct<0)return;
        if(method)++methods.at(*method);
        if(fraction==1)++completedItems;
        task.report(phase,completedItems,items.size(),unsigned(pct),label,item.relative.generic_u8string());
    };
    std::unique_ptr<Codec> device;
    DeviceUsage usage(task,device);
    std::unique_ptr<source::Session> session;
    WorkBudget schedule{jobs,1};
    auto gpu=[&]() -> Codec& {if(!device)device=std::make_unique<Codec>(selected,schedule.inner);return *device;};
    auto original=[&]() -> source::Session& {
        if(!session)session=std::make_unique<source::Session>(gpu(),fast);
        return *session;
    };
    auto load = [&](const batch::Item& item) {
        task.checkpoint();
        try {
            // Read CPU-only originals straight into the output allocation.
            // Consume and revalidate the header from this same open handle.
            const bool host=!packing && item.cpuOnly && !item.tiff;
            source::Header h;
            auto data=task.tracked(Backend::cpu,Phase::reading,item.size,[&]{
                return read(item,host?&h:nullptr);
            });
            if(weighted)step(item,.25,"已读取");
            if (host) {
                checkSourceType(item,h);
                if (h.sourceMarker==source::imageMarker)
                    return source::decodeCommonPayload(h,std::move(data),task);
                check(h.method==source::raw,"Unexpected CPU image recipe");
                task.tracked(Backend::cpu,Phase::verifying,h.original,[&]{
                    source::validateOriginal(h,data);
                });
            }
            return data;
        } catch(const Cancelled&) { throw; }
        catch(const std::exception& e) {
            throw Error(item.source.u8string()+": "+e.what());
        }
    };
    auto save = [&](const batch::Item& item,const Bytes& data) {
        std::optional<U> method;
        if(packing&&source::exact(data.data(),data.size()))
            method=source::Header::read(data.data(),data.size(),data.size()).method;
        task.tracked(Backend::cpu,Phase::writing,data.size(),[&]{
            const auto path=stage.dir/item.relative;
            shfile::Output out(path,0644);
            out.write(data);out.finish();
        });
        step(item,1,"",method);
    };
    if(packing&&pixelsOnly){
        schedule=workBudget(jobs,selected);
        batch::run(items,schedule.outer,load,[&](const batch::Item&,Bytes& data){
            auto& codec=gpu();
            return retryPixels(codec,[&]{releasePixelScratch(codec);},[&]{
                return task.tracked(codec.backend(),Phase::encoding,data.size(),[&]{
                    return codec.encodePng(data,fast?Preset::fast:Preset::normal);
                });
            });
        },save);
    } else {
        if(packing)for(size_t j=0;j<items.size();++j){
            task.checkpoint();
            auto& item=items[j];
            std::ifstream in(shfile::inputPath(item.source),std::ios::binary);
            Byte head[256]{};
            in.read(reinterpret_cast<char*>(head),sizeof(head));
            const size_t n=size_t(in.gcount());
            item.cpuOnly=image_source::detect(head,n)!=image_source::unknown||
                image_source::supportedExtension(batch::fold(item.source.extension().u8string()));
            item.tiff=tiff::signature(head,n)&&item.size<=tiff::maxSource;
            if(bmp::signature(head,n)||item.cpuOnly)item.solitary=true;
        }
        const bool hasTiff=std::any_of(items.begin(),items.end(),[](const auto& item){return item.tiff;});
        // Common standalone CPU records require no nested SPD2 region workers.
        if (hasTiff || std::any_of(items.begin(),items.end(),[](const auto& item){return !item.cpuOnly;}))
            schedule=workBudget(jobs,selected);
        auto cpuConvert=[&](batch::Group g,std::vector<Bytes>& data){
            try{
                check(data.size()==1&&items[g.begin].cpuOnly,"Invalid CPU source group");
                if(!packing)return std::move(data); // verified during CPU load
                const auto kind=image_source::detect(data.front().data(),data.front().size());
                const auto ext=batch::fold(items[g.begin].source.extension().u8string());
                check(image_source::matchesExtension(kind,ext),"Image source signature does not match extension");
                const auto digest=task.tracked(Backend::cpu,Phase::verifying,data.front().size(),[&]{
                    return shp::sha(data.front());
                });
                auto output=task.tracked(Backend::cpu,Phase::encoding,data.front().size(),[&]{
                    return source::encodeCommonImage(data.front(),fast,digest);
                });
                check(!output.empty(),"Image source type changed during encoding");
                std::vector<Bytes> result;result.push_back(std::move(output));return result;
            }catch(const Cancelled&){throw;}
            catch(const std::exception& e){throw Error(items[g.begin].source.u8string()+": "+e.what());}
        };
        auto deviceConvert=[&](batch::Group g,std::vector<Bytes>& data){
            try{
                check(!items[g.begin].cpuOnly,"CPU image source dispatched on GPU owner");
                if(packing){
                    source::Session::EncodeStep progress;
                    if(weighted)progress=[&](size_t slot,const char* label,double fraction){
                        check(slot<g.end-g.begin,"Invalid GSC batch progress slot");
                        step(items[g.begin+slot],fraction,label);
                    };
                    return original().encode(data,task,nullptr,progress);
                }
                if(source::exact(data.front().data(),data.front().size())){
                    for(size_t j=0;j<data.size();++j)checkSourceType(items[g.begin+j],data[j]);
                    return original().decode(data,task);
                }
                check(data.size()==1&&items[g.begin].relative.extension()==".png","Invalid legacy GSC batch");
                auto& codec=gpu();
                std::vector<Bytes> legacy;
                legacy.push_back(retryPixels(codec,[&]{if(session)session->release();else releasePixelScratch(codec);},[&]{
                    return codec.decodePng(data.front(),task);
                }));
                return legacy;
            }catch(const Cancelled&){throw;}
            catch(const BudgetError&){throw;}
            catch(const std::exception& e){throw Error(items[g.begin].source.u8string()+": "+e.what());}
        };
        if(hasTiff){
            // TIFF is CPU-prepared even when it then needs a GPU. Unsupported
            // or malformed classic TIFF can be stored by the CPU lane without
            // initializing a device. The writer verifies restored originals.
            const auto groups=batch::groups(items,source::maxBatch,source::maxRows);
            using Buffers=std::vector<Bytes>;
            struct Packet{
                Buffers data;
                std::optional<source::TiffPrepared> tiff;
                std::optional<source::TiffReplay> replay;
                bool store=false;
            };
            auto readGroup=[&](size_t i){
                const auto g=groups[i];Packet packet;
                packet.data.reserve(g.end-g.begin);
                for(size_t j=g.begin;j<g.end;++j)packet.data.push_back(load(items[j]));
                return packet;
            };
            auto cpu=[&](size_t i){
                auto packet=readGroup(i);const auto g=groups[i];
                if(!items[g.begin].tiff){
                    packet.data=cpuConvert(g,packet.data);return packet;
                }
                check(packet.data.size()==1,"TIFF requires an independent source group");
                if(packing){
                    const auto kind=image_source::detect(packet.data.front().data(),packet.data.front().size());
                    check(kind==image_source::tiff&&image_source::matchesExtension(kind,
                          batch::fold(items[g.begin].source.extension().u8string())),"TIFF source type changed during encoding");
                    packet.tiff=task.tracked(Backend::cpu,Phase::verifying,packet.data.front().size(),[&]{
                        return source::prepareTiff(packet.data.front());
                    });
                    if(!packet.tiff)packet.data=cpuConvert(g,packet.data);
                }else{
                    checkSourceType(items[g.begin],packet.data.front());
                    packet.replay=source::inspectTiffRecipe(packet.data.front());
                }
                return packet;
            };
            auto deviceTask=[&](size_t i,std::optional<Packet> prior){
                check(bool(prior),"GSC device packet was not prepared");
                auto packet=std::move(*prior);
                if(packet.tiff){
                    auto encoded=task.tracked(gpu().backend(),Phase::encoding,packet.data.front().size(),[&]{
                        return original().encodeTiff(packet.data.front(),*packet.tiff);
                    });
                    if(encoded.empty())packet.store=true;
                    else packet.data.front()=std::move(encoded);
                }else if(packet.replay){
                    packet.data.front()=task.tracked(gpu().backend(),Phase::decoding,packet.data.front().size(),[&]{
                        return original().decodeTiff(packet.data.front(),*packet.replay);
                    });
                }else packet.data=deviceConvert(groups[i],packet.data);
                return packet;
            };
            const size_t cap=mixed::budget(shlimit::budgetBytes());
            const auto stats=mixed::runPrepared(groups.size(),schedule.outer,cap,
                [&](size_t i){const auto g=groups[i];return g.end==g.begin+1&&items[g.begin].cpuOnly;},
                [&](size_t i){const auto g=groups[i];const size_t bytes=4ull*g.bytes+g.rows+(1u<<20);
                    return g.bytes>source::maxBatch||g.rows>source::maxRows?std::max(bytes,cap+1):bytes;},
                cpu,readGroup,deviceTask,[](const Packet& p){return bool(p.tiff)||bool(p.replay);},
                [&](size_t i,Packet packet){
                    const auto g=groups[i];
                    if(packet.tiff)packet.data.front()=packet.store?source::storeTiffFallback(packet.data.front(),*packet.tiff):
                        source::finishTiffRecipe(*packet.tiff,packet.data.front());
                    if(packet.replay)task.tracked(Backend::cpu,Phase::verifying,packet.data.front().size(),[&]{
                        source::validateTiffOriginal(packet.data.front(),*packet.replay);
                    });
                    check(packet.data.size()==g.end-g.begin,"Invalid GSC TIFF batch count");
                    for(size_t j=g.begin;j<g.end;++j)save(items[j],packet.data[j-g.begin]);
                });
            mixed::report(packing?"gsc-pack":"gsc-unpack",stats,device&&device->onCpu(),schedule.outer,device?device->cpuJobs():1);
        }else if(std::any_of(items.begin(),items.end(),[](const batch::Item& item){return item.cpuOnly;})){
            const auto stats=batch::runGroupedMixed(items,source::maxBatch,source::maxRows,schedule.outer,
                mixed::budget(shlimit::budgetBytes()),load,cpuConvert,deviceConvert,save);
            mixed::report(packing?"gsc-pack":"gsc-unpack",stats,device&&device->onCpu(),schedule.outer,device?device->cpuJobs():1);
        }else batch::runGrouped(items,source::maxBatch,source::maxRows,schedule.outer,load,deviceConvert,save,jobs);
    }
    check(completedItems==items.size(),"Incomplete GSC1 batch");
    task.report(Phase::publishing);
    stage.commit(stage.dir);
    return {items.size(),methods[source::recipe]+methods[source::bytes]+methods[source::bmpRaster]+methods[source::tiffRaster],
            methods[source::jpegCpu],methods[source::raw],device?device->backend():Backend::cpu};
}
} // namespace

BatchResult packDirectory(const fs::path& input,const fs::path& output,const ReadOptions& options,
                          ImageMode mode,bool fast) {
    return runTask(TaskKind::encodeBatch,options,[&](const ReadOptions& task) {
        check(mode==ImageMode::original || mode==ImageMode::pixels,"Invalid GSC1 batch mode");
        return processBatch(task,input,output,true,fast,mode==ImageMode::pixels);
    });
}

BatchResult unpackDirectory(const fs::path& input,const fs::path& output,const ReadOptions& options) {
    return runTask(TaskKind::decodeBatch,options,[&](const ReadOptions& task) {
        return processBatch(task,input,output,false,false,false);
    });
}

BatchResult packImages(const std::vector<fs::path>& inputs,const fs::path& output,
                       const ReadOptions& options,ImageMode mode,bool fast) {
    return runTask(TaskKind::encodeBatch,options,[&](const ReadOptions& task) {
        check(mode==ImageMode::original || mode==ImageMode::pixels,"Invalid GSC1 batch mode");
        return processBatch(task,{},output,true,fast,mode==ImageMode::pixels,&inputs);
    });
}
} // namespace mica::gsc
