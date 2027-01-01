// Exercise stored DEFLATE blocks on both the pixel-only and MPR1 capture paths.
#include "../../src/engine/gpu/common/formats/mpr1.hpp"
#include <chrono>
#include <cstdio>
#include <zlib.h>
using namespace mica::gsc;

static Bytes stored(const Bytes& raw) {
    Bytes z{0x78,0x01};
    // A non-final empty block, then lengths on either side of a SIMD edge.
    size_t pos=0;
    for (U step=0;pos<raw.size();++step) {
        const U sizes[]={0,1,31,32,33,511,512,513,65535};
        const U n=std::min<size_t>(sizes[std::min<U>(step,8)],raw.size()-pos);
        z.insert(z.end(),{Byte(pos+n==raw.size()),Byte(n),Byte(n>>8),Byte(~n),Byte(~(n>>8))});
        z.insert(z.end(),raw.begin()+pos,raw.begin()+pos+n);
        pos+=n;
    }
    const auto sum=adler32(1,raw.data(),U(raw.size()));
    for (int k=24;k>=0;k-=8) z.push_back(Byte(sum>>k));
    return z;
}

static void exercise(Context& ctx,U w,U h) {
    Bytes pixels,raw;
    const U row=w*3;
    for(U y=0;y<h;++y) {
        raw.push_back(0);
        for(U x=0;x<row;++x) raw.push_back(Byte(x*31+y*57));
        pixels.insert(pixels.end(),raw.end()-row,raw.end());
    }
    auto wire=stored(raw);
    png::Codec png(ctx);
    Buffer input(ctx);
    auto data=input.reserve(wire.size());
    std::vector<png::Image> jobs{{0,U(wire.size()),w,h,3}};
    for(bool capture:{false,true}) {
        ctx.upload(data,wire.data(),wire.size());
        const auto start=std::chrono::steady_clock::now();
        auto results=capture?png.prepare(data,U(wire.size()),jobs):png.decodePixels(data,U(wire.size()),jobs);
        const auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        check(results.size()==1 && !results[0].status,"stored inflate failed");
        Bytes output(pixels.size());
        ctx.download(output.data(),png.pixels(),output.size());
        check(output==pixels,"wrong pixels");
        printf("PASS %ux%u capture=%d input=%zu ms=%.3f peak=%zu\n",w,h,capture,wire.size(),ms,ctx.peak);
    }
    if(w<512) {
        auto slices=png.finish(data,U(wire.size()),jobs,{1});
        check(!slices[0].status && slices[0].recipeBytes,"missing recipe");
        auto result=png.decode(png.pixels(),U(pixels.size()),png.recipes(),slices[0].recipeBytes,jobs,slices);
        check(result.size()==1 && !result[0],"stored replay failed");
        Bytes output(wire.size());
        ctx.download(output.data(),png.idat(),output.size());
        check(output==wire,"stored replay mismatch");
        for(size_t where : {size_t(10),wire.size()-1}) {
            wire[where]^=1;
            ctx.upload(data,wire.data(),wire.size());
            check(png.prepare(data,U(wire.size()),jobs)[0].status!=0,"accepted invalid LEN/NLEN or Adler");
            wire[where]^=1;
        }
        ctx.upload(data,wire.data(),wire.size());
        --jobs[0].bytes;
        check(png.prepare(data,U(wire.size()-1),jobs)[0].status!=0,"accepted truncated stream");
        puts("PASS stored replay, length complement, checksum and truncation");
    }
}

int main() {
    @autoreleasepool {
        try {
            Context ctx;ctx.open();
            exercise(ctx,253,109);
            exercise(ctx,3840,2160);
            check(!ctx.allocated,"stored test retained scratch");
        } catch(const std::exception& e) {
            std::fprintf(stderr,"%s\n",e.what());return 1;
        }
    }
}
