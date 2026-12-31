#include "../../src/engine/gpu/common/formats/png_metadata.hpp"
#include <iostream>
#ifdef MICA_METAL
#include "../../src/engine/gpu/common/formats/gsc1.hpp"
#endif

using namespace mica::gsc;
namespace pm=pngmeta;
static void big(Bytes& out,U n) {
    for(int i=3;i>=0;--i) out.push_back(Byte(n>>(8*i)));
}
static Bytes chunk(const char* tag, const Bytes& data) {
    Bytes b;
    big(b,U(data.size())); b.insert(b.end(),tag,tag+4);
    b.insert(b.end(),data.begin(),data.end());
    big(b,pm::crc(b.data()+4,b.size()-4));
    return b;
}
static void add(Bytes& a,const Bytes& b) { a.insert(a.end(),b.begin(),b.end()); }
template<class F> void reject(F f) {
    try { f(); }
    catch(const Error&) { return; }
    throw Error("Malformed metadata was accepted");
}
static Bytes png(const Bytes& pre={},const Bytes& post={},Byte type=6) {
    Bytes p={137,80,78,71,13,10,26,10};
    add(p,chunk("IHDR",{0,0,0,1,0,0,0,1,8,type,0,0,0}));
    add(p,pre);
    // Valid stored zlib stream for one 1x1 RGBA row, all zero.
    add(p,chunk("IDAT",{0x78,0x01,0x01,0x05,0,0xfa,0xff,0,0,0,0,0,0,0x05,0,0x01}));
    add(p,post);
    add(p,chunk("IEND",{}));
    return p;
}
static Bytes frame() { return Bytes{1,2,3,4}; }

int main() {
    check(pm::crc(reinterpret_cast<const Byte*>("123456789"),9)==0xcbf43926u,"CRC golden vector");
    Bytes pre=chunk("gAMA",{0,0,0xb1,0x8f});
    add(pre,chunk("cHRM",Bytes(32,0)));
    add(pre,chunk("sRGB",{0}));
    add(pre,chunk("pHYs",{0,0,0x0b,0x13,0,0,0x0b,0x13,1}));
    add(pre,chunk("eXIf",{'I','I',42,0,8,0,0,0,0,0,0,0,0,0}));
    add(pre,chunk("iTXt",{'X','M','P',0,0,0,0,0,'a'}));
    add(pre,chunk("vpAg",{0,2,3,0xff}));
    Bytes post=chunk("tEXt",{'n','o','t','e',0,'x'});
    add(post,chunk("vpBg",{1,2}));
    auto original=png(pre,post);
    auto m=pm::collect(original,6,4);
    check(m.pre==pre && m.post==post,"metadata order and bytes");
    auto f=frame(), old=f;
    pm::append(f,m);
    check(f.size()==old.size()+pm::overhead+pre.size()+post.size(),"exact overhead");
    check(std::equal(old.begin(),old.end(),f.begin()),"old raster unchanged");
    auto trailer=pm::read(f.data(),f.size(),old.size(),4);
    auto restored=png(); pm::restore(restored,trailer);
    check(restored==original,"exact compatible metadata restored at original region");
    pm::append(old,{}); check(old==frame(),"no metadata: no new bytes");
    check(!pm::read(old.data(),old.size(),old.size(),4).pre.size,"legacy read");
    auto corrupt=f; corrupt[15]^=1;
    reject([&]{pm::read(corrupt.data(),corrupt.size(),old.size(),4);});
    corrupt=f; corrupt[0]^=1;
    reject([&]{pm::read(corrupt.data(),corrupt.size(),old.size(),4);});
    corrupt=f; corrupt.pop_back();
    reject([&]{pm::read(corrupt.data(),corrupt.size(),old.size(),4);});
    reject([&]{pm::read(f.data(),f.size(),old.size(),0);});
    reject([&]{pm::collect(png(chunk("vpAG",{})),6,4);});
    reject([&]{pm::collect(png({},chunk("gAMA",{0,0,1,0})),6,4);});
    reject([&]{pm::collect(png(chunk("iCCP",{'g',0,0}),{},0),0,3);});
    reject([&]{pm::collect(png(chunk("sBIT",{8,8,8}),{},2),2,4);});
    auto bad=pre; bad.back()^=1;
    reject([&]{pm::collect(png(bad),6,4);});
    auto duplicate=pre; add(duplicate,chunk("gAMA",{0,0,0,1}));
    reject([&]{pm::collect(png(duplicate),6,4);});
    // Recomputed suffix CRC cannot bypass per-chunk validation, ordering, critical
    // chunk exclusions, or the per-chunk boundaries.
    for(auto badMetadata : {chunk("IDAT",{}),chunk("fcTL",{}),chunk("vpAG",{}),bad}) {
        auto unsafe=frame(); pm::append(unsafe,{badMetadata,{}});
        reject([&]{pm::read(unsafe.data(),unsafe.size(),old.size(),4);});
    }
#ifdef MICA_METAL
    // A syntactically valid legacy 1x1 tiled header. The payload is not
    // GPU-decoded here; this tests the real standalone and archive readers.
    Frame header{Frame::signature,Frame::tiled,3,1,1,3,3,1,0,2,0};
    Bytes core(reinterpret_cast<const Byte*>(&header),reinterpret_cast<const Byte*>(&header)+sizeof(header));
    pm::putLittle(core,0); pm::putLittle(core,2);
    core.insert(core.end(),{1,2}); pm::putLittle(core,pm::crc(core.data(),core.size()));
    const size_t rasterBytes=core.size();
    check(Frame::readImageFile(core.data(),core.size()).channels==3,"actual legacy reader");
    pm::append(core,{chunk("tEXt",{'n',0,'v'}),{}});
    size_t readLength=0; pm::Trailer parsed;
    check(Frame::readImageFile(core.data(),core.size(),&readLength,&parsed).channels==3 &&
          readLength==rasterBytes && parsed.pre.size,"actual suffix reader");
    reject([&]{Frame::read(core.data(),core.size());});
    core.back()^=1;
    reject([&]{Frame::readImageFile(core.data(),core.size());});
#endif
    std::cout<<"GSC PNG metadata host contract: PASS\n";
}
