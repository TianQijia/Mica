#include "../../src/engine/gpu/common/formats/gsc_source_layout.hpp"
#include <cassert>
#include <iostream>
using namespace mica::gsc;
int main(){
    source::Header h;
    h.method=source::raw;h.original=h.payload=77;h.width=3;h.height=4;h.rows=40;h.format=8|2<<8;
    h.digest[0]=0x42;
    Bytes original(77,123);
    auto stream=h.write(original);
    assert(source::exact(stream.data(),stream.size()));
    auto got=source::Header::read(stream.data(),source::headerBytes,stream.size());
    assert(got.original==original.size()&&got.payload==original.size()&&got.digest==h.digest);
    assert(Bytes(stream.begin()+source::headerBytes,stream.end())==original);
    auto reject=[](auto action){
        try{action();}catch(const Error&){return true;}return false;
    };
    assert(reject([&]{source::Header::read(stream.data(),stream.size(),source::headerBytes-1);}));
    assert(reject([&]{source::Header::read(stream.data(),stream.size(),stream.size()-1);}));
    stream[8]=3;
    assert(reject([&]{source::Header::read(stream.data(),stream.size(),stream.size());}));
    std::cout<<"GSC source layout: PASS\n";
}
