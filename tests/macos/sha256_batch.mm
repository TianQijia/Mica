// Run from the repository root with tests/macos/sha256_batch.sh.
#include "../../src/engine/gpu/metal/runtime/driver.hpp"
#include <CommonCrypto/CommonDigest.h>
#include <chrono>
#include <cstdio>
#include <random>

using namespace mica::gsc;

static void trial(Context& ctx, const std::vector<U>& lengths) {
    std::vector<U> spans;
    Bytes bytes;
    std::mt19937 random(1947);
    for (const auto n : lengths) {
        bytes.push_back(0x5a); // non-contiguous, unaligned streams
        spans.push_back(U(bytes.size()));
        spans.push_back(n);
        for (U j=0; j<n; ++j) bytes.push_back(Byte(random()));
    }
    const U count=U(lengths.size());
    constexpr auto width=CC_SHA256_DIGEST_LENGTH;
    Bytes expected(count*width+32,0xa5), actual(expected);
    using Clock=std::chrono::steady_clock;
    auto start=Clock::now();
    for (U i=0; i<count; ++i)
        CC_SHA256(bytes.data()+spans[2*i],spans[2*i+1],expected.data()+i*width);
    auto hashed=Clock::now();
    Buffer src(ctx), index(ctx), out(ctx);
    ctx.upload(src.reserve(bytes.size()),bytes.data(),bytes.size());
    ctx.upload(index.reserve(spans.size()*4),spans.data(),spans.size()*4);
    ctx.upload(out.reserve(actual.size()),actual.data(),actual.size());
    auto submitted=Clock::now();
    ctx.run("gsc_sha256_batch",(count+127)/128,128,src.data(),index.data(),out.data(),count);
    ctx.download(actual.data(),out.data(),actual.size());
    auto end=Clock::now();
    check(actual==expected,"Metal SHA-256 mismatch or write outside digest range");
    printf("PASS streams=%u input=%zu cpu_ms=%.3f dispatch_read_ms=%.3f with_upload_ms=%.3f peak=%zu\n",
           count,bytes.size()-count,(hashed-start).count()/1e6,(end-submitted).count()/1e6,
           (end-hashed).count()/1e6,ctx.peak);
}
int main() {
    @autoreleasepool {
        try {
            Context ctx;
            ctx.open();
            printf("Metal device: %s\n",ctx.name.c_str());
            trial(ctx,{0,1,3,55,56,57,63,64,65,119,120,127,128,129});
            for (U n : {1,31,127,128,129,257,512,1025}) {
                std::vector<U> sizes(n);
                for (U i=0;i<n;++i) sizes[i]=i;
                trial(ctx,sizes);
            }
            trial(ctx,{1000000,1024*1024+55,1024*1024+56});
            for (U n : {64,512,4096}) trial(ctx,std::vector<U>(n,8192));
            check(!ctx.allocated,"digest scratch not released");
            return 0;
        } catch (const std::exception& e) {
            fprintf(stderr,"%s\n",e.what());return 1;
        }
    }
}
