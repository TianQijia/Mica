// Binary pipe for tests/cuda/byte_reference.py. Uses the native host codec.
#include "../../src/engine/cpu/gsc/internal.hpp"
#include <iostream>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
using namespace mica::gsc;
int main(int argc,char** argv) {
    if (argc!=2 || std::string(argv[1])!="--vectors") return 2;
#ifdef _WIN32
    _setmode(_fileno(stdin),_O_BINARY);
    _setmode(_fileno(stdout),_O_BINARY);
#endif
    cpu::Codec codec;
    U h[2];
    while (std::cin.read(reinterpret_cast<char*>(h),8)) {
        if (h[1]>(4u<<20)) return 2;
        Bytes source(h[1]),result;
        if (!std::cin.read(reinterpret_cast<char*>(source.data()),source.size())) return 2;
        U rc=0;
        try {
            if (h[0]==1) result=codec.encodeBytes(source.data(),source.size());
            else {
                cpu::Reader packet(source.data(),source.size());
                check(packet.header.mode==Frame::bytes,"expected bytes");
                result.resize(packet.header.size);
                cpu::decodeBlocks(packet,result.data(),U(result.size()),1);
                cpu::checkRaw(packet.header,result.data());
            }
        } catch (const Error&) { rc=1;result.clear(); }
        const U response[]={rc,U(result.size())};
        std::cout.write(reinterpret_cast<const char*>(response),8);
        if (!result.empty()) std::cout.write(reinterpret_cast<char*>(result.data()),result.size());
        std::cout.flush();
    }
    return 0;
}
