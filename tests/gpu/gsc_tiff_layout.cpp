#include "../../src/engine/gpu/common/formats/tiff_layout.hpp"
#include "../../src/engine/gpu/common/formats/gsc_source_layout.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
namespace fs=std::filesystem;
using namespace mica::gsc;

static Bytes read(const fs::path& path){
    std::ifstream f(path,std::ios::binary);
    check(bool(f),"Cannot read TIFF fixture");
    return Bytes(std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>());
}
template<class F> void reject(F f){
    try{f();}
    catch(const Error&){return;}
    throw Error("Invalid TIFF fixture or replay was accepted");
}
static Bytes hostCopy(const std::vector<mica_png::Span>& spans,const Bytes& shell,const Bytes& raster,size_t length){
    // Independently simulate only the generic disjoint copy contract. The
    // GPU raster and native device kernels are validated by native tests.
    Bytes out(length),used(length,0);
    for(const auto& s:spans){
        const auto& src=s.idat?raster:shell;
        check(s.source<=src.size()&&s.bytes<=src.size()-s.source&&s.destination<=length&&s.bytes<=length-s.destination,
              "Invalid span bounds");
        for(size_t i=0;i<s.bytes;++i){
            check(!used[s.destination+i],"Overlapping output span");
            used[s.destination+i]=1;
            out[s.destination+i]=src[s.source+i];
        }
    }
    check(std::all_of(used.begin(),used.end(),[](Byte b){return b==1;}),"Incomplete output coverage");
    return out;
}
int main(int argc,char** argv){
    check(argc==2,"Usage: test_tiff_layout FIXTURE_DIRECTORY");
    const auto root=fs::u8path(argv[1]);
    unsigned good=0,bad=0;
    for(const auto& item:fs::directory_iterator(root)){
        const auto name=item.path().filename().u8string();
        auto bytes=read(item.path());
        const bool native=name.rfind("little-",0)==0||name.rfind("big-",0)==0;
        if(!native){
            reject([&]{(void)tiff::Layout::read(bytes.data(),bytes.size());});
            ++bad;continue;
        }
        auto plan=tiff::prepare(bytes);const auto& layout=plan.layout;
        check(layout.width==257&&layout.height==129&&layout.strips.size()==8,"Wrong TIFF geometry");
        check(layout.bigEndian==(name.rfind("big-",0)==0),"Wrong TIFF byte order");
        check(layout.channels==unsigned(name[name.find('-')+1]-'0'),"Wrong TIFF channels");
        check(layout.strips.front().offset>layout.strips.back().offset,"Fixture strips not physically shuffled");
        auto pixels=hostCopy(plan.gather,bytes,{},layout.raster);
        auto reconstruct=tiff::assemble(layout.strips,U(bytes.size()),layout.raster);
        auto restored=hostCopy(reconstruct,plan.shell,pixels,bytes.size());
        check(restored==bytes&&tiff::same(layout,tiff::Layout::read(restored.data(),restored.size())),
              "TIFF exact shell/reconstruction mismatch");
        auto invalid=layout.strips;invalid[0].offset=UINT32_MAX;
        reject([&]{(void)tiff::assemble(invalid,U(bytes.size()),layout.raster);});
        invalid=layout.strips;invalid[1].offset=invalid[0].offset;
        reject([&]{(void)tiff::assemble(invalid,U(bytes.size()),layout.raster);});
        auto broken=bytes;broken[4]=broken[5]=broken[6]=broken[7]=255;
        reject([&]{(void)tiff::Layout::read(broken.data(),broken.size());});
        source::Header h;
        h.sourceMarker=source::tiffMarker;h.method=source::tiffRaster;h.original=U(bytes.size());
        h.payload=128;h.width=layout.width;h.height=layout.height;
        h.format=layout.channels|(layout.bigEndian?256u:0);h.rows=layout.raster;
        auto packet=h.write(Bytes(h.payload,0));
        check(source::Header::read(packet.data(),packet.size(),packet.size()).rows==layout.raster,"TIF1 header parse");
        packet[32]^=1;
        reject([&]{(void)source::Header::read(packet.data(),packet.size(),packet.size());});
        ++good;
    }
    check(good==6&&bad>=10,"Missing TIFF fixtures");
    std::cout<<"TIFF host contract: "<<good<<" exact strip/shell fixtures, "<<bad<<" safe fallback layouts; malformed bounds rejected\n";
}

