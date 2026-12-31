#include "../../src/engine/gpu/common/formats/gsa_cpu_block.hpp"
#include <cassert>
#include <random>
#include <iostream>
using namespace mica::gsc;
int main(){
    Bytes repeated(250000,42);
    auto compressed=cpu_block::encode(repeated,false,false);
    assert(compressed.kind==cpu_block::zstd&&compressed.payload.size()<repeated.size());
    assert(cpu_block::decode(compressed.payload,compressed.kind,U(repeated.size()))==repeated);
    Bytes noise(250000);std::mt19937 gen(7);for(auto& v:noise)v=Byte(gen());
    auto stored=cpu_block::encode(noise,false,false);
    assert(stored.kind==cpu_block::store&&stored.payload==noise);
    auto forced=cpu_block::encode(repeated,true,false);
    assert(forced.kind==cpu_block::store&&forced.payload==repeated);
    assert(cpu_block::decode(forced.payload,forced.kind,U(repeated.size()))==repeated);
    auto bad=compressed.payload;bad.push_back(0);
    for(const auto& bytes:{bad,Bytes(compressed.payload.begin(),compressed.payload.end()-1)}){
        bool rejected=false;try{(void)cpu_block::decode(bytes,cpu_block::zstd,U(repeated.size()));}catch(const Error&){rejected=true;}
        assert(rejected);
    }
    bool wrongLength=false;
    try{(void)cpu_block::decode(compressed.payload,cpu_block::zstd,U(repeated.size()-1));}catch(const Error&){wrongLength=true;}
    assert(wrongLength);
    const Bytes jpeg{0xff,0xd8,0xff};
    const Bytes zip{'P','K',3,4};
    const Bytes movie{0,0,0,20,'f','t','y','p','i','s','o','m',0,0,0,0,'m','p','4','2'};
    const Bytes audio{'f','L','a','C'};
    const Bytes plain{'t','e','x','t'};
    assert(cpu_block::compressedSource(jpeg.data(),jpeg.size()));
    assert(cpu_block::compressedSource(zip.data(),zip.size()));
    assert(cpu_block::compressedSource(movie.data(),movie.size()));
    assert(cpu_block::compressedSource(audio.data(),audio.size()));
    assert(!cpu_block::compressedSource(plain.data(),plain.size()));
    std::cout<<"CPU Zstd/store: strict frame bounds, exact replay, random and compressed-media fallback passed\n";
}
