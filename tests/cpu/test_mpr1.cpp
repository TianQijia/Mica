// Native CPU MPR1 regression. Compile without MICA_TEST_MPR1_GPU for
// a standalone, GPU/SDK-independent test (only fixture generation uses zlib).
#include "../../src/engine/cpu/gsc/mpr1.hpp"
#ifdef MICA_TEST_MPR1_GPU
#include "../../src/engine/gpu/common/formats/mpr1.hpp"
#endif
#include <zlib.h>
#include <iostream>
#include <set>
#include <tuple>

using namespace mica::gsc;
namespace mpr=cpu::mpr1;
namespace {
struct Fixture { U w,h,c; Bytes idat,pixels; };
Bytes compress(const Bytes& raw, int level, int strategy, int flush, int window=15) {
    z_stream z{};
    check(deflateInit2(&z,level,Z_DEFLATED,window,8,strategy)==Z_OK,"Cannot create fixture");
    Bytes result(compressBound(uLong(raw.size()))+1024);
    z.next_out=result.data();z.avail_out=uInt(result.size());
    z.next_in=const_cast<Byte*>(raw.data());z.avail_in=uInt(raw.size()/2);
    bool ok=deflate(&z,flush)==Z_OK&&!z.avail_in;
    z.avail_in=uInt(raw.size()-raw.size()/2);
    ok=ok&&deflate(&z,Z_FINISH)==Z_STREAM_END&&!z.avail_in;
    result.resize(z.total_out);
    const bool closed=deflateEnd(&z)==Z_OK;
    check(ok&&closed,"Cannot compress fixture");
    return result;
}
Fixture fixture(U w,U h,U c,U key,int level,int strategy,int flush,U style,int window=15) {
    Bytes pic(size_t(w)*h*c),raw;
    raw.reserve(pic.size()+h);
    U row=w*c,seed=876541u+key;
    for(U y=0;y<h;++y) {
        U f=(key+y)%5;
        if(style==1||style==2||style==3||style==4) f=0;
        raw.push_back(Byte(f));
        for(U x=0;x<row;++x) {
            U at=y*row+x;
            int a=x>=c?pic[at-c]:0,b=y?pic[at-row]:0,d=y&&x>=c?pic[at-row-c]:0;
            int p=a+b-d,da=std::abs(p-a),db=std::abs(p-b),dd=std::abs(p-d);
            int pred[]{0,a,b,(a+b)/2,da<=db&&da<=dd?a:db<=dd?b:d};
            seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;
            Byte v=Byte(x*7+y*13+x*y%(3+key));
            if(style==1) v=0;
            if(style==2) v=Byte(seed);
            if(style==3) v=x>=64?pic[at-64]:Byte(seed);
            if(style==4) v=x>=4096?pic[at-4096]:(y>0&&x<300?pic[at-row]:Byte(seed));
            pic[at]=v;
            raw.push_back(Byte(v-pred[f]));
        }
    }
    return {w,h,c,compress(raw,level,strategy,flush,window),std::move(pic)};
}
U read32(const Byte* p) {
    return U(p[0])|U(p[1])<<8|U(p[2])<<16|U(p[3])<<24;
}
std::vector<Fixture> fixtures() {
    std::vector<Fixture> samples;
    // Alternate accepted 284+31 encoding of the length 258, plus nonzero
    // final unused bits. Existing GPU reader explicitly distinguishes it.
    samples.push_back({258,1,1,{0x78,0x01,0x63,0x18,0xf9,0x00,0xf0,0x01,0x03,0x00,0x01},Bytes(258)});
    constexpr int strategies[]{Z_DEFAULT_STRATEGY,Z_FILTERED,Z_RLE,Z_HUFFMAN_ONLY,Z_FIXED};
    constexpr int flushes[]{Z_BLOCK,Z_SYNC_FLUSH,Z_FULL_FLUSH};
    constexpr int levels[]{0,1,3,6,9};
    for(U i=0;i<48;++i)
        samples.push_back(fixture(63+i%7,129+i*2,1+(i&3),i,levels[i%5],strategies[(i/4)%5],flushes[i%3],i%4));
    samples.push_back(fixture(5461,32,3,5,9,Z_DEFAULT_STRATEGY,Z_SYNC_FLUSH,4));
    samples.push_back(fixture(5461,32,3,8,6,Z_DEFAULT_STRATEGY,Z_SYNC_FLUSH,4));
    samples.push_back(fixture(253,73,1,3,6,Z_DEFAULT_STRATEGY,Z_BLOCK,0,9));
    samples.push_back(fixture(1,1,1,0,6,Z_DEFAULT_STRATEGY,Z_BLOCK,0));
    samples.push_back(fixture(64,64,4,1,9,Z_RLE,Z_SYNC_FLUSH,1));
    return samples;
}
template<class F> void rejected(F&& f) {
    try {f();} catch(const Error&) {return;}
    throw Error("Malformed MPR1 data accepted");
}
void emptyBlocks() {
    Bytes raw(129);
    for(U i=1;i<raw.size();++i) raw[i]=Byte(i%32);
    auto normal=compress(raw,6,Z_FIXED,Z_NO_FLUSH);
    Bytes z={normal[0],normal[1]};
    for(U i=0;i<32768;++i) z.insert(z.end(),{0,0,0,255,255});
    z.insert(z.end(),normal.begin()+2,normal.end());
    Bytes pixels(raw.begin()+1,raw.end());
    check(mpr::decodePixels(z,128,1,1)==pixels,"CPU MPR1 empty block resume failed");
    auto capture=mpr::capture(z,128,1,1);
    check(capture.pixels==pixels&&capture.recipe.empty(),"Excess block index not handled");
}
void testCpu(const std::vector<Fixture>& samples,std::vector<mpr::Capture>& records) {
    std::set<std::tuple<U,U,U>> model;
    for(const auto& f:samples) {
        auto r=mpr::capture(f.idat,f.w,f.h,f.c);
        check(!r.recipe.empty(),"Missing CPU MPR1 fixture recipe");
        check(r.pixels==f.pixels,"Incorrect CPU MPR1 pixels");
        check(mpr::decodePixels(f.idat,f.w,f.h,f.c)==f.pixels,"Incorrect CPU MPR1 decodePixels");
        check(mpr::decode(r.pixels,f.w,f.h,f.c,r.recipe,U(f.idat.size()))==f.idat,
              "CPU MPR1 did not recreate exact IDAT bytes");
        U m=read32(r.recipe.data()+16);
        model.emplace(m&15,m>>24,(m>>12)&4095);
        records.push_back(std::move(r));
    }
    const auto& f=samples.front();
    const auto& r=records.front();
    for(U offset:{0u,4u,8u,12u,19u,20u,23u,24u,28u,32u,33u}) {
        Bytes broken=r.recipe;
        broken[offset]^=128;
        rejected([&]{mpr::replay(r.pixels,broken,f.w,f.h,f.c,U(f.idat.size()));});
    }
    auto damaged=f.idat;damaged.back()^=1;
    rejected([&]{mpr::decodePixels(damaged,f.w,f.h,f.c);});
    auto invalid=r.pixels;invalid.back()^=1;
    rejected([&]{mpr::replay(invalid,r.recipe,f.w,f.h,f.c,U(f.idat.size()));});
    auto extra=f.idat;extra.insert(extra.end()-4,0);
    rejected([&]{mpr::decodePixels(extra,f.w,f.h,f.c);});
    emptyBlocks();
    std::cout<<"PASS CPU MPR1 "<<samples.size()<<" exact stream fixtures; model kind/profile/lazy:";
    for(auto [k,l,la]:model) std::cout<<" "<<k<<"/"<<l<<"/"<<la;
    std::cout<<std::endl;
}
#ifdef MICA_TEST_MPR1_GPU
void testGpu(const std::vector<Fixture>& samples,const std::vector<mpr::Capture>& cpuRecords) {
    Context ctx;
    ctx.open();
    Buffer source(ctx),canvas(ctx),recipes(ctx);
    Bytes allIdat,allPixels,allRecipes;
    std::vector<png::Image> jobs;
    std::vector<png::Slice> cpuSlices;
    for(size_t i=0;i<samples.size();++i) {
        const auto& f=samples[i];const auto& r=cpuRecords[i];
        jobs.push_back({U(allIdat.size()),U(f.idat.size()),f.w,f.h,f.c});
        cpuSlices.push_back({0,U(allPixels.size()),U(allRecipes.size()),U(r.recipe.size())});
        allIdat.insert(allIdat.end(),f.idat.begin(),f.idat.end());
        allPixels.insert(allPixels.end(),r.pixels.begin(),r.pixels.end());
        allRecipes.insert(allRecipes.end(),r.recipe.begin(),r.recipe.end());
    }
    png::Codec gpu(ctx);
    ctx.upload(source.reserve(allIdat.size()),allIdat.data(),allIdat.size());
    auto slices=gpu.encode(source.data(),U(allIdat.size()),jobs);
    U n=0,p=0;
    for(size_t i=0;i<slices.size();++i) {
        const auto& s=slices[i];const auto& f=samples[i];
        check(!s.status&&s.recipeBytes,"GPU test fixture did not produce recipe");
        n=std::max(n,s.recipeOffset+s.recipeBytes);
        p=std::max(p,s.pixelOffset+U(f.pixels.size()));
    }
    Bytes nativeRecipes(n),nativePixels(p);
    ctx.download(nativeRecipes.data(),gpu.recipes(),n);
    ctx.download(nativePixels.data(),gpu.pixels(),p);
    size_t same=0;
    for(size_t i=0;i<samples.size();++i) {
        const auto& s=slices[i];const auto& f=samples[i];
        Bytes rec(nativeRecipes.begin()+s.recipeOffset,nativeRecipes.begin()+s.recipeOffset+s.recipeBytes);
        Bytes pix(nativePixels.begin()+s.pixelOffset,nativePixels.begin()+s.pixelOffset+f.pixels.size());
        check(pix==f.pixels,"Incorrect GPU MPR1 pixels");
        check(mpr::decode(pix,f.w,f.h,f.c,rec,U(f.idat.size()))==f.idat,"GPU -> CPU MPR1 replay failed");
        same+=rec==cpuRecords[i].recipe;
    }
    gpu.release();
    ctx.upload(canvas.reserve(allPixels.size()),allPixels.data(),allPixels.size());
    ctx.upload(recipes.reserve(allRecipes.size()),allRecipes.data(),allRecipes.size());
    auto status=gpu.decode(canvas.data(),U(allPixels.size()),recipes.data(),U(allRecipes.size()),jobs,cpuSlices);
    for(U s:status) check(!s,"CPU -> GPU MPR1 replay failed");
    Bytes restored(allIdat.size());ctx.download(restored.data(),gpu.idat(),restored.size());
    check(restored==allIdat,"CPU -> GPU MPR1 changed IDAT bytes");
    std::cout<<"PASS native GPU <-> CPU MPR1 "<<samples.size()<<" fixtures each direction, "
             <<same<<" identical recipe bytes, device "<<ctx.name<<std::endl;
}
#endif
}
int main() {
    try {
        auto samples=fixtures();
        std::vector<mpr::Capture> records;
        testCpu(samples,records);
#ifdef MICA_TEST_MPR1_GPU
        testGpu(samples,records);
#endif
        return 0;
    } catch(const std::exception& e) {std::cerr<<e.what()<<std::endl;return 1;}
}
