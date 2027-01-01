// Minimal memory test driver. Read a tightly sized raster or a GSC1 frame
// on standard input, write a frame or the raw decoded bytes to standard output.
#include "../../src/engine/cpu/gsc/codec.hpp"
#include <iostream>
#include <iterator>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
using namespace mica::gsc;
int main(int argc,char** argv) {
    try {
#ifdef _WIN32
        _setmode(_fileno(stdin),_O_BINARY);
        _setmode(_fileno(stdout),_O_BINARY);
#endif
        std::ios::sync_with_stdio(false);
        Bytes data(std::istreambuf_iterator<char>(std::cin),{});
        if (argc!=2 && argc!=7) return 2;
        cpu::Codec codec(unsigned(std::stoul(argv[1])));
        View result;
        if (argc==2) result=codec.decodeImage(data.data(),data.size());
        else {
            U w=U(std::stoul(argv[2])),h=U(std::stoul(argv[3]));
            U c=U(std::stoul(argv[4])),s=U(std::stoul(argv[5]));
            check(data.size()==Wide(h)*s,"Input size");
            result=codec.encodeImage(data.data(),w,h,c,s,std::stoi(argv[6])?Preset::fast:Preset::normal);
            const auto& stats=codec.statistics();
            const auto frame=Frame::read(result.data,result.size);
            std::cerr<<"CPU SPD2 mode "<<frame.mode<<" fits "<<stats.fits<<" samples "<<stats.samples
                     <<" nonzero "<<stats.nonzero<<" jobs "<<codec.jobs()<<"\n";
            auto pixels=codec.decodeImage(result.data,result.size);
            check(pixels.size==data.size() && !std::memcmp(data.data(),pixels.data,pixels.size),"Round trip mismatch");
        }
        if (result.size) std::cout.write(reinterpret_cast<const char*>(result.data),result.size);
        return std::cout?0:2;
    } catch (const std::exception& error) {
        std::cerr<<error.what()<<'\n';
        return 1;
    }
}
