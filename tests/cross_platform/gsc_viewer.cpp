#include "../../src/engine/gpu/common/formats/gsc_viewer.hpp"
#include "../../src/engine/gpu/common/formats/gsc_source.hpp"
#include "../../src/engine/gpu/common/formats/gsc_common_source.hpp"
#include "../../src/engine/gpu/common/formats/gpb1.hpp"
#include <fstream>
#include <iostream>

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
        std::ifstream input(source,std::ios::binary);
        Bytes expected(fs::file_size(source));
        check(bool(input.read(reinterpret_cast<char*>(expected.data()),expected.size())),"Missing fixture");
        check(inspect(packed).original==expected.size() && readOriginal(packed,opt)==expected,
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
