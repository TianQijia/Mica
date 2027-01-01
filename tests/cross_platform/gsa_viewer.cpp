#include "../../src/engine/gpu/common/formats/gsa1.hpp"
#include <atomic>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace mica::gsc;

namespace {
Bytes load(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    check(bool(in), "Missing fixture");
    return Bytes(std::istreambuf_iterator<char>(in), {});
}

template<class Exception = Error, class Fn> void reject(Fn fn) {
    try { fn(); }
    catch (const Exception&) { return; }
    throw Error("Expected request to fail");
}

void pixels(const Preview& p, U w, U h, U colours) {
    check(p.pixels() && !p.originalVerified && p.width == w && p.height == h &&
          p.channels == 3 && p.stride == w*3 && p.data.size() == h*p.stride, "Invalid RGB preview");
    for (U y=0; y<h; ++y) for (U x=0; x<w; ++x) {
        U i=(x+3*y)%colours;
        auto rgb=p.data.data()+y*p.stride+3*x;
        check(rgb[0]==i && rgb[1]==5*i+11 && rgb[2]==3*i+7, "Wrong RGB pixel");
    }
}

void run(const fs::path& root, Backend backend, bool memoryOnly) {
    const auto archive=root/"legacy.gsa", input=root/"input";
    ReadOptions opt;
    opt.backend=backend;
    opt.jobs=4;
    Usage usage;
    opt.usage=&usage;
    const std::string a="images/a.png", b="images/b.png";
    const gsa1::Selection pair{b,a,"images\\a.png",b};
    auto info=gsa1::visit(archive,[](const auto&){},[](size_t,const auto&){});
    opt.expectedIndex=info.indexSha256;
    opt.requireSelection=true;
    reject([&]{gsa1::readSelected(archive,{},opt);});
    (*opt.expectedIndex)[0]^=1;
    reject([&]{gsa1::preview(archive,a,opt);});
    (*opt.expectedIndex)[0]^=1;
    opt.requireSelection=false;
    size_t count=0;
    opt.progress=[&](size_t done, size_t total) {
        check(total==1 && done==++count, "Shared batch visited more than once");
    };
    auto rows=gsa1::readSelected(archive,pair,opt);
    check(count==1 && rows.size()==2 && rows[0].name==a && rows[1].name==b &&
          rows[0].data==load(input/a) && rows[1].data==load(input/b), "Wrong member order or bytes");
    count=0;
    auto previews=gsa1::previewSelected(archive,pair,opt);
    check(count==1 && previews.size()==2 && previews[0].name==a && previews[1].name==b, "Preview batch");
    pixels(previews[0].image,257,129,7);
    pixels(previews[1].image,259,131,13);
    check(usage.backend==backend && (backend==Backend::cpu ? !usage.peakDeviceBytes :
          usage.peakDeviceBytes && usage.peakDeviceBytes<=usage.deviceBudget),"Wrong engine counters");
    opt.progress={};
    auto all=gsa1::readSelected(archive,{},opt);
    check(all.size()==12, "Missing entry");
    for (const auto& e:all) {
        check(e.directory==fs::is_directory(input/e.name), "Wrong entry type");
        if (!e.directory) check(e.data==load(input/e.name), "Wrong member data");
    }
    auto docs=gsa1::readSelected(archive,{"docs/a.txt","docs/","docs/empty","docs","other.txt"},opt);
    check(docs.size()==6 && docs[0].directory && docs[1].name=="docs/empty", "Directory expansion");
    for (auto name:{"images/photo.jpg","images/rgb.tiff","docs/b.txt"}) {
        auto p=gsa1::preview(archive,name,opt);
        check(!p.pixels() && p.originalVerified && p.data==load(input/name), "Expected verified bytes");
    }
    auto bmp=gsa1::preview(archive,"images/rgb.bmp",opt);
    check(bmp.pixels() && !bmp.originalVerified && bmp.width==513 && bmp.height==129, "BMP preview");
    reject([&]{gsa1::readFile(archive,"docs",opt);});
    reject([&]{gsa1::preview(archive,"images",opt);});
    for(auto name:{"","/","../other.txt","C:\\docs","docs//a.txt","docs/missing","docs/../docs"}) {
        reject([&]{gsa1::readSelected(archive,{"docs",name},opt);});
    }
    opt.maxBytes=0;
    check(gsa1::readFile(archive,"docs/empty.bin",opt).empty(), "Zero-length file");
    reject<BudgetError>([&]{gsa1::readFile(archive,a,opt);});
    opt.maxBytes=rows[0].data.size()+rows[1].data.size()-1;
    reject<BudgetError>([&]{gsa1::readSelected(archive,pair,opt);});
    opt.maxBytes=previews[0].image.data.size()+previews[1].image.data.size()-1;
    reject<BudgetError>([&]{gsa1::previewSelected(archive,pair,opt);});
    ++opt.maxBytes;
    check(gsa1::previewSelected(archive,pair,opt).size()==2, "Exact preview boundary");

    // Invalidate a ticket on batch completion. A stale A must be discarded
    // even when the latest request also targets A.
    std::atomic<unsigned> generation{1};
    size_t displayed=0;
    for (unsigned ticket=1;ticket<=3;++ticket) {
        opt.cancelled=[&,ticket]{return generation.load()!=ticket;};
        opt.progress=[&,ticket](size_t,size_t){if(ticket<3)++generation;};
        try {
            auto p=gsa1::preview(archive,ticket==2?b:a,opt);
            check(ticket==generation.load(), "Stale task returned a result");
            pixels(p,257,129,7);
            ++displayed;
        } catch(const Cancelled&) { check(ticket!=3,"Latest request cancelled"); }
    }
    check(displayed==1,"Stale preview");
    if (memoryOnly) return;

    const auto out=root/"selected";
    opt.progress=[&](size_t,size_t){++generation;};
    reject<Cancelled>([&]{gsa1::restoreSelected(archive,out,{"docs",a,b},opt);});
    check(!fs::exists(out),"Cancelled extraction published");
    opt.cancelled={};
    opt.progress={};
    opt.maxBytes=0;
    gsa1::restoreSelected(archive,{},pair,opt);
    gsa1::restoreSelected(archive,out,{"docs/empty",a,b,a},opt);
    check(fs::is_directory(out/"docs/empty") && !fs::exists(out/"docs/a.txt") &&
          load(out/a)==load(input/a) && load(out/b)==load(input/b),"Selective restore failed");
    auto bad=load(archive);
    bad[8]^=1;
    const auto damaged=root/"damaged.gsa";
    std::ofstream(damaged,std::ios::binary).write(reinterpret_cast<char*>(bad.data()),bad.size());
    opt.maxBytes=1u<<20;
    reject([&]{gsa1::readFile(damaged,"docs/a.txt",opt);});
    reject([&]{gsa1::preview(damaged,"docs/a.txt",opt);});
    reject([&]{gsa1::restoreSelected(damaged,root/"broken",{"docs",a},opt);});
    check(!fs::exists(root/"broken"),"Broken extraction published");
    check(gsa1::readFile(damaged,a,opt)==load(input/a), "Unrelated batch decoded");
    generation=0;
    opt.cancelled=[&]{return generation.load()!=0;};
    opt.progress=[&](size_t,size_t){++generation;};
    reject<Cancelled>([&]{gsa1::pack(root/"cancelled.gsa",{input.u8string()},opt);});
    check(!fs::exists(root/"cancelled.gsa"),"Cancelled pack published");

    // A completed last batch may still be cancelled before publication.
    opt.progress={};
    generation=0;
    Wide encoded=0, verified=0;
    std::vector<ProgressEvent> events;
    opt.onProgress=[&](const ProgressEvent& e) {
        events.push_back(e);
        if (e.state!=TaskState::running) return;
        check(e.completed<=e.total,"Progress overrun");
        if (e.phase==Phase::encoding) encoded=e.completed;
        if (e.phase==Phase::verifying) verified=e.completed;
        if (e.phase==Phase::publishing) ++generation;
    };
    auto expect=[&](TaskState state,bool published=false) {
        check(!events.empty() && events.front().percent==0 && events.back().state==state &&
              events.back().published==published,"Invalid terminal state");
        unsigned previous=0;
        LaneProgress cpu{}, gpu{};
        for (size_t i=0;i<events.size();++i) {
            const auto& e=events[i];
            const auto checkLane=[&](LaneProgress& old,const LaneProgress& lane) {
                check(lane.active+lane.completed<=lane.total && lane.completed>=old.completed &&
                      lane.total>=old.total && lane.bytes>=old.bytes,"Invalid activity counters");
                if(e.state!=TaskState::running) check(!lane.active,"Work left active at termination");
                if(e.state==TaskState::succeeded) check(lane.completed==lane.total,"Missing completed work");
                old=lane;
            };
            checkLane(cpu,e.cpu);
            checkLane(gpu,e.gpu);
            check(e.cpu.backend==Backend::cpu && (!gpu.total || e.gpu.backend==backend),
                  "Incorrect work backend");
            if(backend==Backend::cpu)check(!gpu.total,"CPU reported GPU work");
            if(e.activityOnly)check(e.state==TaskState::running && e.percent==previous,
                                    "Activity moved global progress");
            check(e.percent>=previous && (e.percent==100)==(e.state==TaskState::succeeded) &&
                  (i+1==events.size() || e.state==TaskState::running),"Invalid progress sequence");
            previous=e.percent;
        }
        if(state==TaskState::succeeded) check(cpu.completed && cpu.bytes,"Missing CPU work");
        events.clear();
    };
    reject<Cancelled>([&]{gsa1::pack(root/"late.gsa",{input.u8string()},opt);});
    expect(TaskState::cancelled);
    check(encoded && verified==encoded && !fs::exists(root/"late.gsa"),"Premature pack success");
    generation=0;
    reject<Cancelled>([&]{gsa1::restoreSelected(archive,root/"late",pair,opt);});
    expect(TaskState::cancelled);
    check(!fs::exists(root/"late"),"Premature extraction success");
    generation=0;
    opt.onProgress=[&](const ProgressEvent& e) {
        events.push_back(e);
        if (e.state==TaskState::running && e.phase==Phase::reading && e.completed==e.total) ++generation;
    };
    reject<Cancelled>([&]{gsa1::visit(archive,[](const auto&){},[](size_t,const auto&){},opt);});
    expect(TaskState::cancelled);
    generation=0;
    opt.onProgress=[&](const ProgressEvent& e){events.push_back(e);};
    reject([&]{gsa1::readSelected(damaged,{"docs"},opt);});
    expect(TaskState::failed);
    gsa1::restoreSelected(archive,{},pair,opt);
    expect(TaskState::succeeded);
    gsa1::restoreSelected(archive,root/"published",pair,opt);
    expect(TaskState::succeeded,true);
}
} // namespace

int main(int argc,char** argv) {
    try {
        check(argc==3||argc==4,"Expected fixture root and backend [--memory-only]");
        run(fs::u8path(argv[1]),parseBackend(argv[2]),argc==4);
        std::cout<<"PASS GSA1 viewer "<<argv[2]<<" shared batch, originals, pixels, budgets, cancellation\n";
    } catch(const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
