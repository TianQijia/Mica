#include "../../src/engine/gpu/common/formats/gsc_viewer.hpp"
#include "../../src/engine/gpu/common/formats/gsc_source.hpp"
#include "../../src/engine/gpu/common/formats/gsc_common_source.hpp"
#include "../../src/engine/gpu/common/formats/gpb1.hpp"
#include "../../src/engine/common/file_io.hpp"
#include <atomic>
#include <fstream>
#include <iostream>
#include <set>

namespace {
namespace fs = std::filesystem;
using namespace mica::gsc;

template<class Expected = Error, class Operation> void reject(Operation fn, const char* why) {
    try { fn(); }
    catch (const Expected&) { return; }
    throw Error(why);
}

void save(const fs::path& path, const Bytes& bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    out.close();
    check(bool(out), "Cannot write test fixture");
}

void big(Bytes& bytes, U n) {
    for (int shift : {24,16,8,0}) bytes.push_back(Byte(n >> shift));
}
void chunk(Bytes& png, const char* type, const Bytes& data) {
    big(png, U(data.size()));
    const auto start = png.size();
    png.insert(png.end(), type, type+4);
    png.insert(png.end(), data.begin(), data.end());
    big(png, pngmeta::crc(png.data()+start, png.size()-start));
}

// A stored DEFLATE block makes the recipe profitable on every encoder.
Bytes makePng(U w, U h, const Bytes& rgb, bool transparency = false) {
    Bytes png{137,80,78,71,13,10,26,10};
    Bytes ihdr;
    big(ihdr,w);
    big(ihdr,h);
    ihdr.insert(ihdr.end(),{8,2,0,0,0});
    chunk(png,"IHDR",ihdr);
    if (transparency) chunk(png,"tRNS",Bytes(6));
    const U n = h*(w*3+1);
    check(n<65536, "Test block too big");
    Bytes idat{120,1,1,Byte(n),Byte(n>>8),Byte(~n),Byte(~n>>8)};
    for (U y=0; y<h; ++y) {
        idat.push_back(0);
        idat.insert(idat.end(),rgb.begin()+y*3*w,rgb.begin()+(y+1)*3*w);
    }
    U a=1, b=0;
    for (size_t i=7;i<idat.size();++i) {
        a=(a+idat[i])%65521;
        b=(b+a)%65521;
    }
    big(idat,(b<<16)|a);
    chunk(png,"IDAT",idat);
    chunk(png,"IEND",{});
    return png;
}

Bytes makeBmp(U w, U h, const Bytes& rgb) {
    const U stride=(w*3+3)&~3u;
    Bytes bmp(54+stride*h);
    bmp[0]='B'; bmp[1]='M';
    source::put(bmp.data()+2,U(bmp.size()));
    source::put(bmp.data()+10,54);
    source::put(bmp.data()+14,40);
    source::put(bmp.data()+18,w);
    source::put(bmp.data()+22,h);
    bmp[26]=1; bmp[28]=24;
    for(U y=0;y<h;++y) for(U x=0;x<w;++x) {
        for(U c=0;c<3;++c) bmp[54+(h-y-1)*stride+x*3+c]=rgb[(y*w+x)*3+2-c];
    }
    return bmp;
}

Bytes bytes(const fs::path& path) {
    std::ifstream input(path,std::ios::binary);
    Bytes data(fs::file_size(path));
    check(bool(input.read(reinterpret_cast<char*>(data.data()),data.size())),"Cannot read fixture");
    return data;
}

void diskOperations(const fs::path& root, Backend backend, const Bytes& png, const Bytes& rgb) {
    shfile::Stage scratch(root/"work");
    const auto source=scratch.dir/"source.png", encoded=scratch.dir/"original.gsc";
    const auto output=scratch.dir/"restored.png", pixels=scratch.dir/"pixels.gsc";
    const auto generated=scratch.dir/"generated.png", bad=scratch.dir/"broken.gsc";
    save(source,png);
    Usage usage;
    ReadOptions opt;
    opt.backend=backend;
    opt.maxBytes=0; // Disk and validation operations have no retained output.
    opt.usage=&usage;
    std::atomic<bool> stop{false};
    opt.cancelled=[&]{return stop.load();};
    std::vector<ProgressEvent> events;
    std::vector<Phase> phases;
    Wide read=0,written=0;
    std::optional<Phase> cancelAt;
    bool cancelPng=false,cancelWriter=false;
    fs::path competing;
    opt.onProgress=[&](const ProgressEvent& event) {
        events.push_back(event);
        if (event.state!=TaskState::running) return;
        phases.push_back(event.phase);
        if (event.phase==Phase::reading) read=event.completed;
        if (event.phase==Phase::writing) written=event.completed;
        if (event.phase==Phase::publishing && !competing.empty()) save(competing,{42});
        if (cancelAt==event.phase) stop=true;
        if (!event.activityOnly && event.kind==TaskKind::encodeBatch && event.phase==Phase::encoding) {
            if (cancelPng && !event.completed && event.percent>25) stop=true;
            if (cancelWriter && event.completed==1) stop=true;
        }
    };
    auto expect=[&](TaskKind kind, TaskState state, bool published=false) {
        check(!events.empty() && events.back().state==state && events.back().published==published,
              "Incorrect final image task state");
        for (size_t i=0; i<events.size(); ++i) {
            const auto& e=events[i];
            check(e.kind==kind,"Wrong image progress task kind");
            check((!e.total || e.completed<=e.total) && e.percent<=100,"Image progress out of bounds");
            check((e.percent==100)==(e.state==TaskState::succeeded),"Premature image completion");
            if (i+1<events.size())
                check(e.state==TaskState::running && !e.published,"Duplicate terminal image event");
        }
        events.clear();
        phases.clear();
        read=written=0;
    };
    auto clean=[&] {
        for(const auto& child:fs::directory_iterator(scratch.dir))
            check(!child.is_directory(),"Leaked temporary image stage");
    };
    auto used=[&] {
        check(usage.backend==backend,"Wrong image backend");
        if (backend==Backend::cpu)
            check(!usage.deviceBudget&&!usage.peakDeviceBytes,"CPU reported GPU use");
        else
            check(usage.peakDeviceBytes&&usage.peakDeviceBytes<=usage.deviceBudget,"Wrong device usage");
    };
    const auto packed=packImage(source,encoded,opt);
    check(packed.mode==ImageMode::original && packed.extension==".png" &&
          packed.backend==backend && packed.info.hasOriginal() &&
          packed.inputBytes==png.size() && packed.outputBytes==fs::file_size(encoded),
          "Wrong image pack result");
    check(!phases.empty() && phases.front()==Phase::scanning && phases.back()==Phase::publishing &&
          std::find(phases.begin(),phases.end(),Phase::encoding)!=phases.end() &&
          read==packed.inputBytes && written==packed.outputBytes,"Incomplete pack progress");
    expect(TaskKind::encodeImage,TaskState::succeeded,true);
    used();
    const auto before=bytes(encoded);
    reject([&]{packImage(source,encoded,opt);},"Overwrote GSC output");
    expect(TaskKind::encodeImage,TaskState::failed);
    check(bytes(encoded)==before,"Existing GSC output changed");
    const auto verified=verifyImage(encoded,opt);
    check(verified.inputBytes==before.size() && !verified.outputBytes && !phases.empty() &&
          phases.back()==Phase::verifying,"Wrong verify result");
    expect(TaskKind::verifyImage,TaskState::succeeded);
    cancelAt=Phase::publishing;
    reject<Cancelled>([&]{unpackImage(encoded,output,opt);},"Published cancelled unpack");
    check(!fs::exists(output) && written==png.size(),"Unpack cancellation failed");
    expect(TaskKind::decodeImage,TaskState::cancelled);
    clean();
    stop=false;
    reject<Cancelled>([&]{packImage(source,pixels,opt,ImageMode::pixels);},"Published cancelled pack");
    check(!fs::exists(pixels),"Pack cancellation failed");
    expect(TaskKind::encodeImage,TaskState::cancelled);
    used();
    clean();
    stop=false;
    cancelAt=Phase::verifying;
    reject<Cancelled>([&]{packImage(source,pixels,opt,ImageMode::pixels);},"Cancelled codec returned");
    check(!fs::exists(pixels),"Created a file after codec cancellation");
    expect(TaskKind::encodeImage,TaskState::cancelled);
    used(); // Capture the device peak when the codec exits via exception.
    stop=false;
    cancelAt.reset();
    const auto restored=unpackImage(encoded,output,opt);
    check(restored.outputBytes==png.size() && bytes(output)==png && !phases.empty() &&
          phases.back()==Phase::publishing,"Wrong original unpack");
    expect(TaskKind::decodeImage,TaskState::succeeded,true);
    reject([&]{unpackImage(encoded,output,opt);},"Overwrote unpacked image");
    expect(TaskKind::decodeImage,TaskState::failed);
    const auto raster=packImage(source,pixels,opt,ImageMode::pixels,true);
    check(raster.mode==ImageMode::pixels && raster.extension==".png" &&
          raster.channels==3 && raster.backend==backend && !raster.info.hasOriginal(),
          "Wrong raster pack result");
    expect(TaskKind::encodeImage,TaskState::succeeded,true);
    check(verifyImage(pixels,opt).mode==ImageMode::pixels,"Wrong raster verify");
    check(std::any_of(events.begin(),events.end(),[&](const ProgressEvent& event){
        const auto& lane=backend==Backend::cpu?event.cpu:event.gpu;
        return lane.backend==backend && lane.phase==Phase::verifying && lane.active;
    }),"Raster CRC verification ran without a matching backend activity");
    expect(TaskKind::verifyImage,TaskState::succeeded);
    auto checkPngExport=[&] {
        if (backend==Backend::cpu) {
            check(!events.back().gpu.total,"CPU PNG export reported device work");
            return;
        }
        check(std::any_of(events.begin(),events.end(),[&](const ProgressEvent& e) {
            return e.gpu.backend==backend && e.gpu.completed && !e.gpu.active &&
                   e.cpu.active && e.cpu.phase==Phase::encoding;
        }),"PNG compression did not run on the CPU after device download");
    };
    const auto exported=unpackImage(pixels,generated,opt);
    check(exported.outputBytes==fs::file_size(generated) && exported.extension==".png",
          "Wrong PNG export size");
    checkPngExport();
    expect(TaskKind::decodeImage,TaskState::succeeded,true);
    Codec checker(Backend::cpu,1);
    auto stream=checker.encodePng(bytes(generated));
    check(checker.decode(stream.data(),stream.size())==rgb,"PNG export changed pixels");
    auto corrupt=before;
    corrupt[36]^=1;
    save(bad,corrupt);
    reject([&]{verifyImage(bad,opt);},"Bad digest verified");
    expect(TaskKind::verifyImage,TaskState::failed);
    reject([&]{unpackImage(bad,scratch.dir/"bad.png",opt);},"Corrupt original unpacked");
    expect(TaskKind::decodeImage,TaskState::failed);
    check(!fs::exists(scratch.dir/"bad.png"),"Published damaged original");
    opt.maxBytes=png.size();
    check(readOriginal(encoded,opt)==png,"Incorrect original");
    expect(TaskKind::readOriginal,TaskState::succeeded);
    check(preview(pixels,opt).data==rgb && !phases.empty() && phases.back()==Phase::decoding,
          "Missing preview progress");
    expect(TaskKind::previewImage,TaskState::succeeded);
    used();
    cancelAt=Phase::decoding;
    reject<Cancelled>([&]{preview(pixels,opt);},"Stale raster returned");
    expect(TaskKind::previewImage,TaskState::cancelled);
    check(!usage.peakDeviceBytes && !usage.deviceBudget,"Stale usage after early cancellation");
    stop=false;
    cancelAt=Phase::verifying;
    reject<Cancelled>([&]{readOriginal(encoded,opt);},"Stale original returned");
    expect(TaskKind::readOriginal,TaskState::cancelled);
    stop=false;
    cancelAt.reset();
    const auto queue=scratch.dir/"queue";
    reject([&]{packImages({source,source},queue,opt);},"Duplicate batch output");
    expect(TaskKind::encodeBatch,TaskState::failed);
    check(!fs::exists(queue),"Batch collision left a stage");
    opt.jobs=3;
    cancelPng=true;
    reject<Cancelled>([&]{packImages({source,output},queue,opt);},"Missed PNG checkpoint cancellation");
    check(!events.back().completed && !fs::exists(queue),"PNG checkpoint counted a saved file");
    expect(TaskKind::encodeBatch,TaskState::cancelled);
    clean();
    stop=false;
    cancelPng=false;
    cancelWriter=true;
    reject<Cancelled>([&]{packImages({source,output},queue,opt);},"Missed parallel writer cancellation");
    check(events.back().completed==1 && !fs::exists(queue),"Cancelled writer published files");
    expect(TaskKind::encodeBatch,TaskState::cancelled);
    clean();
    stop=false;
    cancelWriter=false;
    cancelAt=Phase::publishing;
    reject<Cancelled>([&]{packImages({source,output},queue,opt);},"Cancelled queue published");
    expect(TaskKind::encodeBatch,TaskState::cancelled);
    check(!fs::exists(queue),"Cancelled queue published a directory");
    stop=false;
    cancelAt.reset();
    competing=scratch.dir/"competing.png";
    reject([&]{unpackImage(encoded,competing,opt);},"Replaced competing output");
    expect(TaskKind::decodeImage,TaskState::failed);
    check(bytes(competing)==Bytes{42},"Competing file changed");
    clean();
    competing.clear();
    const auto frames=scratch.dir/"frames", exports=scratch.dir/"exports";
    fs::create_directory(frames);
    save(frames/"pixels.gsc",bytes(pixels));
    unpackDirectory(frames,exports,opt);
    checkPngExport();
    expect(TaskKind::decodeBatch,TaskState::succeeded,true);
    check(bytes(exports/"pixels.png")==bytes(generated),"Single and batch PNG exports differ");
    auto batch=packImages({source,output},queue,opt);
    check(batch.count==2 && batch.recipes==2 && events.back().completed==2 && events.back().total==2,
          "Queue progress or saved method counts");
    Wide finished=0;
    unsigned percent=0;
    std::set<std::string> checkpoints,saved;
    bool sawReadback=false;
    for(const auto& e:events) {
        if(e.activityOnly || e.phase!=Phase::encoding)continue;
        check(e.unit==Unit::items && e.total==2 && e.percent>=percent && e.percent<99 &&
              e.completed>=finished && e.completed<=finished+1,"Non-monotonic batch progress");
        if(!e.completed && e.percent>25)checkpoints.insert(e.name);
        if(!e.completed && e.percent>75)sawReadback=true;
        if(e.completed>finished)saved.insert(e.name);
        percent=e.percent;
        finished=e.completed;
    }
    check(sawReadback && finished==2 && saved==std::set<std::string>{"source.gsc","restored.gsc"} &&
          checkpoints==saved,"Missing PNG checkpoints, readback progress or completed filenames");
    expect(TaskKind::encodeBatch,TaskState::succeeded,true);
    check(readOriginal(queue/"source.gsc")==png && readOriginal(queue/"restored.gsc")==png,
          "Queue originals differ");
}

void verification(const fs::path& root, Backend backend, const Bytes& png,
                  const Bytes& transparent, const Bytes& bmp, const Bytes& gif) {
    shfile::Stage scratch(root/"verification");
    const auto raw=scratch.dir/"stored";
    fs::create_directory(raw);
    save(raw/"opaque.gif.gsc",source::encodeCommonImage(gif));
    save(raw/"bitmap.gsc",source::storeBmpSource(bmp));
    ReadOptions task;
    task.backend=backend;
    task.jobs=3;
    ProgressEvent last;
    task.onProgress=[&](const ProgressEvent& event) { last=event; };
    check(readOriginal(raw/"opaque.gif.gsc",task)==gif && !last.gpu.total &&
          last.cpu.completed && last.cpu.bytes>=gif.size(),"Raw IMG1 reported device work");
    const auto output=scratch.dir/"originals";
    const auto summary=unpackDirectory(raw,output,task);
    check(summary.backend==Backend::cpu && !last.gpu.total && last.cpu.completed &&
          last.published && bytes(output/"opaque.gif")==gif && bytes(output/"bitmap.bmp")==bmp,
          "Stored original batch used a device or changed data");
    auto damaged=bytes(raw/"opaque.gif.gsc");
    damaged.back()^=1;
    save(raw/"opaque.gif.gsc",damaged);
    reject([&]{unpackDirectory(raw,scratch.dir/"bad-raw",task);},"Corrupted raw batch published");
    check(last.state==TaskState::failed && !last.published && !fs::exists(scratch.dir/"bad-raw"),
          "Raw batch verification did not roll back");

    const auto src=scratch.dir/"pngs", packed=scratch.dir/"records", restored=scratch.dir/"restored";
    fs::create_directory(src);
    save(src/"b.png",transparent);
    save(src/"a.png",png);
    task.digests=backend==Backend::cpu?DigestPolicy::cpu:DigestPolicy::gpu;
    packDirectory(src,packed,task);
    check(readOriginal(packed/"a.gsc",task)==png && readOriginal(packed/"b.gsc",task)==transparent,
          "Incorrect independent GSC digest order");
    unpackDirectory(packed,restored,task);
    check(last.published && bytes(restored/"a.png")==png && bytes(restored/"b.png")==transparent,
          "PNG batch replay changed original data");
    damaged=bytes(packed/"b.gsc");
    damaged[36]^=1; // Valid frame, wrong source digest.
    save(packed/"b.gsc",damaged);
    reject([&]{unpackDirectory(packed,scratch.dir/"bad-group",task);},"Bad grouped digest accepted");
    check(last.state==TaskState::failed && !last.published && !fs::exists(scratch.dir/"bad-group"),
          "Grouped verification did not roll back");
    std::cout<<"PASS raw CPU path, grouped SHA-256 order and rollback\n";
}

void run(const fs::path& root, Backend backend) {
    fs::create_directories(root);
    auto path=root/"viewer.gsc";
    ReadOptions opt;
    opt.backend=backend;
    Codec encoder(Backend::cpu,1);
    source::Session session(encoder);
    constexpr U w=65,h=37;
    Bytes rgb(w*h*3);
    for(U i=0;i<w*h;++i) {
        rgb[i*3]=Byte(i%w);
        rgb[i*3+1]=Byte(i/w);
        rgb[i*3+2]=Byte(i%w+42);
    }

    auto frame=encoder.encodeImage(rgb.data(),w,h,3).copy();
    save(path,frame);
    const auto info=inspect(path);
    check(!info.hasOriginal()&&info.headerBytes==44&&info.record=="FRAME"&&
          info.width==w&&info.height==h&&info.packed==frame.size(),"Wrong frame header");
    check(preview(path,opt).data==rgb,"Wrong frame pixels");
    reject([&]{readOriginal(path,opt);},"Raster presented as an original");
    frame.back()^=1;
    save(path,frame);
    check(inspectJson(inspect(path))==inspectJson(info),"Inspect read the frame payload");
    reject([&]{preview(path,opt);},"Preview ignored a frame checksum");
    frame.resize(43);
    save(path,frame);
    reject([&]{inspect(path);},"Short frame accepted");

    const Bytes gif{'G','I','F','8','9','a',1,0,1,0,128,0,0,0,0,0,255,255,255,
                    44,0,0,0,0,1,0,1,0,0,2,2,68,1,0,59};
    auto opaque=source::encodeCommonImage(gif);
    save(path,opaque);
    const auto img=inspect(path);
    const auto json=inspectJson(img);
    check(img.record=="IMG1"&&img.extension==".gif"&&img.headerBytes==68&&img.sha256.size()==64&&
          json.find("\"width\":null")!=std::string::npos&&json.find("\"height\":null")!=std::string::npos&&
          json.find("\"contentVerified\":false")!=std::string::npos,"Wrong opaque header");
    const auto original=preview(path,opt);
    check(original.originalVerified&&!original.pixels()&&original.data==gif&&readOriginal(path,opt)==gif,
          "Wrong opaque original");
    opaque.back()^=1;
    save(path,opaque);
    check(inspectJson(inspect(path))==json,"Inspect read opaque content");
    reject([&]{preview(path,opt);},"Opaque preview ignored SHA-256");
    opaque.resize(67);
    save(path,opaque);
    reject([&]{inspect(path);},"Short source header accepted");

    const auto png=makePng(w,h,rgb), bmp=makeBmp(w,h,rgb);
    for(const auto* file : {&png,&bmp}) {
        auto packet=session.encode({*file}).front();
        save(path,packet);
        const auto head=inspect(path);
        check(head.method==(file==&png?source::recipe:source::bmpRaster),"Expected raster recipe");
        check(head.headerBytes==68&&head.width==w&&head.height==h&&head.original==file->size(),
              "Wrong source header");
        opt.maxBytes=rgb.size();
        auto view=preview(path,opt);
        check(view.pixels()&&!view.originalVerified&&view.width==w&&view.height==h&&
              view.channels==3&&view.stride==w*3&&view.data==rgb,"Wrong direct preview");
        opt.maxBytes=rgb.size()-1;
        reject<BudgetError>([&]{preview(path,opt);},"Preview exceeded limit");
        opt.maxBytes=file->size()-1;
        reject<BudgetError>([&]{readOriginal(path,opt);},"Original exceeded limit");
        opt.maxBytes=file->size();
        check(readOriginal(path,opt)==*file,"Source changed");
        opt.cancelled=[] { return true; };
        reject<Cancelled>([&]{preview(path,opt);},"Cancelled preview succeeded");
        reject<Cancelled>([&]{readOriginal(path,opt);},"Cancelled original succeeded");
        unsigned checks=0;
        opt.cancelled=[&] { return ++checks>=2; };
        reject<Cancelled>([&]{preview(path,opt);},"Stale preview published");
        opt.cancelled={};
        packet[36]^=1; // Only the declared original digest is damaged.
        save(path,packet);
        check(!preview(path,opt).originalVerified,"Preview claimed full verification");
        reject([&]{readOriginal(path,opt);},"Original ignored SHA-256");
        packet[36]^=1;
        packet.back()^=1;
        save(path,packet);
        reject([&]{preview(path,opt);},"Broken recipe silently accepted");
    }
    auto transparent=makePng(w,h,rgb,true);
    save(path,session.encode({transparent}).front());
    opt.maxBytes=transparent.size();
    auto fallback=preview(path,opt);
    check(!fallback.pixels()&&fallback.originalVerified&&fallback.data==transparent,
          "Truecolor tRNS preview lost transparency");

    PngBatches batch(encoder);
    Bytes encoded;
    check(batch.encode({png,transparent,png},encoded),"Expected shared GPB1");
    opt.maxBytes=2*rgb.size();
    const std::vector<U> sizes{U(png.size()),U(transparent.size()),U(png.size())};
    auto results=batch.preview(encoded,sizes,{true,false,true},opt);
    check(results.size()==3&&results[0].data==rgb&&results[1].data.empty()&&results[2].data==rgb,
          "Incorrect GPB1 subset");
    --opt.maxBytes;
    reject<BudgetError>([&]{batch.preview(encoded,sizes,{true,false,true},opt);},"GPB1 exceeded cumulative limit");
    for(const auto& entry:fs::directory_iterator(root)) check(entry.path()==path,"Unexpected preview output");
    diskOperations(root,backend,png,rgb);
    verification(root,backend,png,transparent,bmp,gif);
}

// Read-only mode accepts viewer_fixtures.py output from an older binary.
void compatibility(const fs::path& root, Backend backend) {
    ReadOptions opt;
    opt.backend=backend;
    const auto oldFrame=preview(root/"pixels.gsc",opt);
    check(oldFrame.pixels()&&!oldFrame.originalVerified,"Legacy frame preview");
    for (const std::string name : {"a.png","b.png","rgb.bmp","rgb.tiff","photo.jpg"}) {
        const auto packed=root/(name+".gsc");
        const auto source=root/"input"/"images"/name;
        const auto expected=bytes(source);
        check(verifyImage(packed,opt).info.original==expected.size() && readOriginal(packed,opt)==expected,
              "Legacy original mismatch");
        auto view=preview(packed,opt);
        if (name=="photo.jpg" || name=="rgb.tiff") {
            check(!view.pixels() && view.originalVerified && view.data==expected,"Legacy native preview");
            continue;
        }
        check(view.channels==3 && !view.originalVerified && view.stride==view.width*3 &&
              view.data.size()==view.stride*view.height,"Legacy raster layout");
        if (name=="a.png") check(view.data==oldFrame.data,"Legacy raster/recipe disagreement");
        for (U y=0;y<view.height;++y) for (U x=0;x<view.width;++x) {
            const auto p=view.data.data()+view.stride*y+x*3;
            if (name=="rgb.bmp") {
                check(p[0]==47 && p[1]==91 && p[2]==(view.height-1-y)%4,"Legacy BMP pixel");
            } else {
                const U i=(x+3*y)%(name=="a.png"?7:13);
                check(p[0]==i && p[1]==5*i+11 && p[2]==3*i+7,"Legacy PNG pixel");
            }
        }
    }
    std::cout<<"PASS legacy GSC viewer PNG/BMP/TIFF/JPEG and pixel frame\n";
}
} // namespace

int main(int argc,char** argv) {
    try {
        mica::gsc::check(argc==3 || argc==4,"Expected scratch directory and backend [legacy fixture root]");
        const auto backend=mica::gsc::parseBackend(argv[2]);
        if (argc==4) compatibility(fs::u8path(argv[3]),backend);
        if (argc!=4 || std::string(argv[1])!="--memory-only") run(fs::u8path(argv[1]),backend);
        std::cout<<"PASS GSC viewer "<<argv[2]<<"\n";
    } catch(const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
