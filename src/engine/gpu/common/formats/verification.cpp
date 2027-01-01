#include "verification.hpp"
#include "gsc1.hpp"
#include "../../../archive/container/archive_hash.hpp"
#include "../runtime/batch_workers.hpp"

namespace mica::gsc {
namespace {
#ifdef MICA_GSC_DEVICE
constexpr size_t maxUpload=32u<<20;
std::vector<OriginalDigest> dispatch(Codec& codec,Device base,
                                    const std::vector<std::array<U,2>>& spans) {
    auto& ctx=codec.device();
    const U n=U(spans.size());
    std::vector<OriginalDigest> results(n);
    Buffer ranges(ctx), hashes(ctx);
    const size_t bytes=spans.size()*sizeof(spans[0]);
    ctx.upload(ranges.reserve(bytes),spans.data(),bytes);
    const size_t output=results.size()*sizeof(OriginalDigest);
    hashes.reserve(output);
    ctx.run("gsc_sha256_batch",(n+127)/128,128,base,ranges.data(),hashes.data(),n);
    ctx.download(results.data(),hashes.data(),output);
    return results;
}
#endif
} // namespace

std::vector<OriginalDigest> deviceDigests(Codec& codec, Device base, size_t available,
                                          const std::vector<std::array<U,2>>& spans,
                                          const ReadOptions& task, bool resident) {
    check(!codec.onCpu(),"GPU verification requires a device");
    check(spans.size()<=UINT32_MAX/sizeof(OriginalDigest) && available<=UINT32_MAX,
          "Invalid device digest dimensions");
    if (spans.empty()) return {};
    Wide bytes=0;
    for (const auto& span:spans) {
        check(span[0]<=available && span[1]<=available-span[0] && (base || !span[1]),
              "Invalid device digest range");
        bytes+=span[1];
    }
#ifdef MICA_GSC_DEVICE
    return task.tracked(codec.backend(),Phase::verifying,bytes,[&] {
        auto result=dispatch(codec,base,spans);
        if (task.usage) {
            // Only the operation's single device owner submits digests.
            ++task.usage->gpuDigestBatches;
            task.usage->gpuDigestMessages+=spans.size();
            task.usage->gpuDigestBytes+=bytes;
            if (resident) task.usage->residentDigestBytes+=bytes;
        }
        return result;
    });
#else
    (void)task;
    (void)bytes;
    (void)resident;
    throw BackendUnavailable("GPU verification not compiled");
#endif
}

std::vector<OriginalDigest> originalDigests(Codec& codec,const std::vector<View>& inputs,
                                            const ReadOptions& task) {
    size_t longest=0;
    Wide bytes=0;
    for (const auto& input:inputs) {
        check(input.data || !input.size,"Missing verification bytes");
        check(input.size<=UINT32_MAX && input.size<=UINT64_MAX-bytes,"Digest input too large");
        longest=std::max(longest,input.size);
        bytes+=input.size;
    }
    if (inputs.empty()) return {};
    const bool required=task.digests==DigestPolicy::gpu;
    if (required) check(!codec.onCpu(),"GPU verification requested without an active GPU");
#ifdef MICA_GSC_DEVICE
    if (!codec.onCpu() && deviceDigestCandidate(task,inputs.size(),longest,bytes)) {
        const Wide charge=bytes+40ull*inputs.size()+(256u<<10);
        const auto& ctx=codec.context();
        if (bytes<=maxUpload && charge<=ctx.limit-std::min(ctx.limit,ctx.allocated)) {
            std::vector<std::array<U,2>> spans;
            spans.reserve(inputs.size());
            Bytes packed;
            packed.reserve(size_t(bytes));
            for (auto v:inputs) {
                task.checkpoint();
                spans.push_back({U(packed.size()),U(v.size)});
                if (v.size) packed.insert(packed.end(),v.data,v.data+v.size);
            }
            auto& device=codec.device();
            Buffer data(device);
            device.upload(data.reserve(std::max<size_t>(1,packed.size())),packed.data(),packed.size());
            return deviceDigests(codec,data.data(),packed.size(),spans,task,false);
        }
        if (required) throw BudgetError("GPU verification exceeds the working-set budget");
    }
#endif
    // A GSC group may already be inside a pipeline. Use only the codec's
    // reserved CPU workers for the inner parallel region.
    std::vector<OriginalDigest> result(inputs.size());
    task.tracked(Backend::cpu,Phase::verifying,bytes,[&] {
        const unsigned workers=bytes>=(512u<<10)?codec.cpuJobs():1;
        parallel(inputs.size(),workers,[&](size_t i) {
            task.checkpoint();
            result[i]=shp::sha(inputs[i].data,inputs[i].size);
        });
    });
    return result;
}
} // namespace mica::gsc
