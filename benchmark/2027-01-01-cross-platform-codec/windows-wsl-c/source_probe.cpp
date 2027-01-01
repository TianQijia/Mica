#include "src/engine/gpu/common/formats/gsc_source.hpp"
#include "src/engine/archive/container/archive_hash.hpp"
#include <fstream>
#include <iostream>
#include <filesystem>
#include <iomanip>
#include <sstream>
using namespace mica::gsc;
namespace fs=std::filesystem;
static std::string hashBytes(const Bytes& f){
    std::ostringstream ss;
    for (auto b:shp::sha(f)) ss<<std::hex<<std::setw(2)<<std::setfill('0')<<unsigned(b);
    return ss.str();
}
int main(int argc,char** argv) {
    try {
        check(argc==5,"dir, backend, jobs, preset");
        std::vector<fs::path> names;
        auto d=fs::u8path(argv[1]);
        for(auto& f:fs::recursive_directory_iterator(d))
            if(f.is_regular_file())names.push_back(f.path());
        std::sort(names.begin(),names.end(),[](const auto& a,const auto& b){return a.generic_u8string()<b.generic_u8string();});
        check(names.size()==13,"fixture mismatch");
        std::vector<Bytes> files,streams;
        for(auto const& p:names){
            std::ifstream in(p,std::ios::binary|std::ios::ate);
            auto n=in.tellg();check(n>=0 && n<(1<<26),"file size");
            files.emplace_back(size_t(n));in.seekg(0);in.read((char*)files.back().data(),n);
            check(in.good(),"short read");
        }
        auto backend=parseBackend(argv[2]);
        const unsigned jobs=std::stoul(argv[3]);
        {
            Codec codec(backend,jobs);
            source::Session pack(codec,std::string(argv[4])=="fast");
            streams=pack.encode(files);
            check(streams.size()==files.size(),"count");
            std::cout<<codec.devicePeak()<<' '<<codec.limit()<<'\n';
        }
        {
            Codec codec(backend,jobs);
            source::Session unpack(codec);
            auto restored=unpack.decode(streams);
            check(files==restored,"source roundtrip mismatch");
            std::cout<<codec.devicePeak()<<' '<<codec.limit()<<'\n';
        }
        for(auto const& f:streams)std::cout<<hashBytes(f)<<'\n';
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}