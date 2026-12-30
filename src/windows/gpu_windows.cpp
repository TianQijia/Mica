// Direct3D 11 Compute backend. All shaders use only Shader Model 5.0.
// A mutex protects the immediate context and the reusable scratch buffers.
#include "gpu_windows.hpp"
#include "../archive/gpu_zstd.hpp"
#include "../image/native/gpu_model.hpp"
#include "../image/native/learn_plan.hpp"
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <memory>
#include <mutex>

namespace {
using Microsoft::WRL::ComPtr;
using shp::Bytes;
namespace shader {
#include "gpu_shaders.inc"
}

constexpr unsigned nvidia=0x10de,amd=0x1002,intel=0x8086;
constexpr D3D_FEATURE_LEVEL feature=D3D_FEATURE_LEVEL_11_0;
struct Adapter {
    shp::GpuAdapter info;
    ComPtr<IDXGIAdapter1> handle;
    std::array<UINT,3> id;
    UINT64 dedicatedVram=0;
    UINT preference=UINT_MAX;
    bool displayProxy=false;
    int vendorOrder() const {
        return info.vendor==nvidia ? 0 : info.vendor==amd ? 1 : info.vendor==intel ? 2 : 3;
    }
};

std::vector<Adapter> adapters() {
    std::vector<Adapter> list;
    std::vector<std::array<UINT,3>> physical;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf())))) return list;
    std::vector<LUID> preferred;
    ComPtr<IDXGIFactory6> factory6;
    if (SUCCEEDED(factory.As(&factory6))) {
        for (UINT k=0;;++k) {
            ComPtr<IDXGIAdapter1> device;
            if (FAILED(factory6->EnumAdapterByGpuPreference(
                k,DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,IID_PPV_ARGS(&device)))) break;
            DXGI_ADAPTER_DESC1 desc{};
            if (SUCCEEDED(device->GetDesc1(&desc)) &&
                !(desc.Flags&(DXGI_ADAPTER_FLAG_SOFTWARE|DXGI_ADAPTER_FLAG_REMOTE)))
                preferred.push_back(desc.AdapterLuid);
        }
    }
    for (UINT i=0;;++i) {
        ComPtr<IDXGIAdapter1> device;
        if (FAILED(factory->EnumAdapters1(i,&device))) break;
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(device->GetDesc1(&desc)) ||
            (desc.Flags&(DXGI_ADAPTER_FLAG_SOFTWARE|DXGI_ADAPTER_FLAG_REMOTE))) continue;
        char name[512];
        if (!WideCharToMultiByte(CP_UTF8,0,desc.Description,-1,name,sizeof(name),nullptr,nullptr)) continue;
        // Indirect displays can masquerade as the renderer, even with a
        // distinct DXGI LUID. Only hide a display proxy when its matching
        // PCI adapter is present. Keep every real card of the same model.
        DISPLAYCONFIG_ADAPTER_NAME config{};
        config.header={DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME,sizeof(config),desc.AdapterLuid,0};
        bool known=DisplayConfigGetDeviceInfo(&config.header)==ERROR_SUCCESS;
        auto prefix=[&](const wchar_t* s) {
            return known && !_wcsnicmp(config.adapterDevicePath,s,std::wcslen(s));
        };
        const std::array<UINT,3> id{desc.VendorId,desc.DeviceId,desc.SubSysId};
        if (prefix(LR"(\\?\PCI#)")) physical.push_back(id);
        bool proxy=prefix(LR"(\\?\ROOT#DISPLAY#)") || prefix(LR"(\\?\IndirectDSP#)");
        UINT rank=UINT_MAX;
        for (UINT k=0;k<preferred.size();++k) {
            if (preferred[k].LowPart==desc.AdapterLuid.LowPart &&
                preferred[k].HighPart==desc.AdapterLuid.HighPart) { rank=k; break; }
        }
        list.push_back({{i,desc.VendorId,name},device,id,desc.DedicatedVideoMemory,rank,proxy});
    }
    list.erase(std::remove_if(list.begin(),list.end(),[&](const Adapter& a) {
        return a.displayProxy && std::find(physical.begin(),physical.end(),a.id)!=physical.end();
    }),list.end());
    return list;
}

struct Failed {};
void check(HRESULT result) { if (FAILED(result)) throw Failed{}; }

struct Buffer {
    ComPtr<ID3D11Buffer> data;
    ComPtr<ID3D11ShaderResourceView> input;
    ComPtr<ID3D11UnorderedAccessView> output;
    UINT capacity=0;

    void reserve(ID3D11Device* device,UINT bytes,UINT bind) {
        if (bytes<=capacity) return;
        // Release the existing buffer first to avoid a 2x transient peak on x86.
        *this={};
        D3D11_BUFFER_DESC d{};
        d.ByteWidth=(bytes+3)&~3u;
        d.BindFlags=bind;
        if (bind==D3D11_BIND_SHADER_RESOURCE) {
            d.Usage=D3D11_USAGE_DYNAMIC;
            d.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        } else if (!bind) {
            d.Usage=D3D11_USAGE_STAGING;
            d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        }
        Buffer next;
        check(device->CreateBuffer(&d,nullptr,&next.data));
        if (bind==D3D11_BIND_SHADER_RESOURCE) {
            D3D11_SHADER_RESOURCE_VIEW_DESC view{};
            view.Format=DXGI_FORMAT_R32_UINT;
            view.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
            view.Buffer.NumElements=d.ByteWidth/4;
            check(device->CreateShaderResourceView(next.data.Get(),&view,&next.input));
        } else if (bind==D3D11_BIND_UNORDERED_ACCESS) {
            D3D11_UNORDERED_ACCESS_VIEW_DESC view{};
            view.Format=DXGI_FORMAT_R32_UINT;
            view.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
            view.Buffer.NumElements=d.ByteWidth/4;
            check(device->CreateUnorderedAccessView(next.data.Get(),&view,&next.output));
        }
        next.capacity=d.ByteWidth;
        *this=std::move(next);
    }
};

struct Mapping {
    ID3D11DeviceContext* context;
    ID3D11Buffer* buffer;
    void* data;
    Mapping(ID3D11DeviceContext* ctx,ID3D11Buffer* buf,D3D11_MAP mode)
        : context(ctx),buffer(buf) {
        D3D11_MAPPED_SUBRESOURCE resource{};
        check(ctx->Map(buf,0,mode,0,&resource));
        data=resource.pData;
    }
    Mapping(const Mapping&)=delete;
    Mapping& operator=(const Mapping&)=delete;
    ~Mapping() { context->Unmap(buffer,0); }
};

struct Engine {
    shp::GpuAdapter adapter;
    std::mutex gate;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID3D11ComputeShader> delta,accumulate,solve,infer,buildIndex,findMatches;
    ComPtr<ID3D11Query> disjoint,start,stop;
    Buffer input[3],jobs,output[2],weights,readback,args;
    ComPtr<ID3D11UnorderedAccessView> zstdClearView;
    ID3D11Buffer* zstdClearBuffer=nullptr;
    UINT zstdClearWords=0;
    bool modelReady=false;

    explicit Engine(const Adapter& a) : adapter(a.info) {
        check(D3D11CreateDevice(a.handle.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,&feature,1,
            D3D11_SDK_VERSION,&device,nullptr,&ctx));
        auto kernel=[&](const auto& code,auto& result) {
            check(device->CreateComputeShader(code,sizeof(code),nullptr,&result));
        };
        kernel(shader::delta,delta);
        kernel(shader::accumulate,accumulate);
        kernel(shader::solve,solve);
        kernel(shader::infer,infer);
        kernel(shader::buildIndex,buildIndex);
        kernel(shader::findMatches,findMatches);
        args.reserve(device.Get(),16,D3D11_BIND_CONSTANT_BUFFER);
        ctx->CSSetConstantBuffers(0,1,args.data.GetAddressOf());
        // Some drivers do not expose usable timestamp counters. Lack of
        // profiling data must never prevent encoding.
        D3D11_QUERY_DESC query{D3D11_QUERY_TIMESTAMP,0};
        if (SUCCEEDED(device->CreateQuery(&query,&start)) && SUCCEEDED(device->CreateQuery(&query,&stop))) {
            query.Query=D3D11_QUERY_TIMESTAMP_DISJOINT;
            device->CreateQuery(&query,&disjoint);
        }
    }
    void upload(Buffer& buf,const void* source,UINT bytes) {
        buf.reserve(device.Get(),bytes,D3D11_BIND_SHADER_RESOURCE);
        Mapping map(ctx.Get(),buf.data.Get(),D3D11_MAP_WRITE_DISCARD);
        std::memcpy(map.data,source,bytes);
        if (bytes%4) std::memset(static_cast<uint8_t*>(map.data)+bytes,0,4-bytes%4);
    }
    void reserve(unsigned index,UINT bytes) {
        if (index==0 && bytes>output[0].capacity) {
            zstdClearView.Reset();
            zstdClearBuffer=nullptr;
            zstdClearWords=0;
        }
        output[index].reserve(device.Get(),bytes,D3D11_BIND_UNORDERED_ACCESS);
    }
    ID3D11UnorderedAccessView* zstdTableUav(UINT words) {
        if (output[0].capacity==4*words) return output[0].output.Get();
        if (zstdClearBuffer!=output[0].data.Get() || zstdClearWords!=words || !zstdClearView) {
            D3D11_UNORDERED_ACCESS_VIEW_DESC view{};
            view.Format=DXGI_FORMAT_R32_UINT;
            view.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
            view.Buffer.NumElements=words;
            ComPtr<ID3D11UnorderedAccessView> next;
            check(device->CreateUnorderedAccessView(output[0].data.Get(),&view,&next));
            zstdClearView=std::move(next);
            zstdClearBuffer=output[0].data.Get();
            zstdClearWords=words;
        }
        return zstdClearView.Get();
    }
    Mapping download(unsigned index,UINT bytes) {
        readback.reserve(device.Get(),bytes,0);
        const D3D11_BOX region{0,0,0,bytes,1,1};
        ctx->CopySubresourceRegion(readback.data.Get(),0,0,0,0,output[index].data.Get(),0,&region);
        return Mapping(ctx.Get(),readback.data.Get(),D3D11_MAP_READ);
    }
    void dispatch(const ComPtr<ID3D11ComputeShader>& kernel,UINT groups,UINT x,UINT y=0,UINT z=0,UINT w=0,
                  ID3D11ShaderResourceView* slot1=nullptr) {
        const UINT constants[]{x,y,z,w};
        ctx->UpdateSubresource(args.data.Get(),0,nullptr,constants,0,0);
        ID3D11ShaderResourceView* srvs[]{input[0].input.Get(),slot1 ? slot1 : input[1].input.Get(),
                                         input[2].input.Get(),weights.input.Get()};
        ID3D11UnorderedAccessView* uavs[]{output[0].output.Get(),output[1].output.Get()};
        ctx->CSSetShaderResources(0,4,srvs);
        ctx->CSSetUnorderedAccessViews(0,2,uavs,nullptr);
        ctx->CSSetShader(kernel.Get(),nullptr,0);
        ctx->Dispatch(groups,1,1);
        ID3D11ShaderResourceView* emptySRV[4]{};
        ID3D11UnorderedAccessView* emptyUAV[2]{};
        ctx->CSSetShaderResources(0,4,emptySRV);
        ctx->CSSetUnorderedAccessViews(0,2,emptyUAV,nullptr);
    }
    double elapsed() const {
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT freq{};
        UINT64 a=0,b=0;
        constexpr UINT flags=D3D11_ASYNC_GETDATA_DONOTFLUSH;
        if (disjoint && ctx->GetData(disjoint.Get(),&freq,sizeof(freq),flags)==S_OK &&
            !freq.Disjoint && freq.Frequency &&
            ctx->GetData(start.Get(),&a,sizeof(a),flags)==S_OK &&
            ctx->GetData(stop.Get(),&b,sizeof(b),flags)==S_OK && b>=a)
            return 1000.*double(b-a)/double(freq.Frequency);
        return 0;
    }
};

std::unique_ptr<Engine> selectDevice() {
    const auto env=std::getenv("MICA_GPU");
    std::string choice=env && *env ? env : "auto";
    for (char& c:choice) if (c>='A' && c<='Z') c=char(c-'A'+'a');
    if (choice=="cpu") return {};
    auto list=adapters();
    std::stable_sort(list.begin(),list.end(),[](const auto& a,const auto& b) {
        if (a.preference!=b.preference) return a.preference<b.preference;
        if (a.dedicatedVram!=b.dedicatedVram) return a.dedicatedVram>b.dedicatedVram;
        return a.vendorOrder()<b.vendorOrder();
    });
    for (const auto& a:list) {
        if (choice!="auto" && choice!=std::to_string(a.info.index) &&
            !(choice=="nvidia" && a.info.vendor==nvidia) &&
            !(choice=="amd" && a.info.vendor==amd) &&
            !(choice=="intel" && a.info.vendor==intel)) continue;
        try { return std::make_unique<Engine>(a); } catch (Failed&) {}
    }
    return {};
}

Engine* engine() {
    static const auto instance=selectDevice();
    if (!instance || FAILED(instance->device->GetDeviceRemovedReason())) return nullptr;
    return instance.get();
}
}

namespace shp {
std::vector<GpuAdapter> gpuAdapters() {
    std::vector<GpuAdapter> list;
    for (const auto& a:adapters()) {
        D3D_FEATURE_LEVEL found{};
        if (SUCCEEDED(D3D11CreateDevice(a.handle.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,&feature,1,
            D3D11_SDK_VERSION,nullptr,&found,nullptr))) list.push_back(a.info);
    }
    return list;
}

std::string gpuDevices() {
    const auto selected=engine();
    std::string result;
    for (const auto& a:gpuAdapters()) {
        if (!result.empty()) result+='\n';
        result+=std::to_string(a.index)+"  "+a.name;
        if (selected && selected->adapter.index==a.index) result+=" [active]";
    }
    if (!selected) {
        if (!result.empty()) result+='\n';
        result+="CPU [active]";
    }
    return result;
}

const char* gpuDevice() {
    try { if (const auto gpu=engine()) return gpu->adapter.name.c_str(); }
    catch (...) {}
    return "";
}

bool gpuDelta(const Bytes& rgb,Bytes& prediction,bool& changed) {
    if (rgb.size()!=prediction.size() || rgb.empty() || &rgb==&prediction ||
        rgb.size()>UINT32_MAX-4u) return false;
    try {
        auto gpu=engine();
        if (!gpu) return false;
        std::lock_guard<std::mutex> lock(gpu->gate);
        // 48 MiB fits common 16 MP images in one readback, below the
        // D3D11 limit of 65535 groups (1024 bytes each). For larger images
        // publish only after *all* chunks have succeeded.
        constexpr size_t chunk=48u<<20;
        Bytes temporary;
        if (rgb.size()>chunk) temporary.resize(rgb.size());
        auto dest=temporary.empty() ? prediction.data() : temporary.data();
        bool diff=false;
        for (size_t pos=0;pos<rgb.size();) {
            UINT n=UINT(std::min(chunk,rgb.size()-pos)),words=(n+3)/4,groups=(words+255)/256;
            gpu->upload(gpu->input[0],rgb.data()+pos,n);
            gpu->upload(gpu->input[1],prediction.data()+pos,n);
            gpu->reserve(0,4*(words+groups));
            gpu->dispatch(gpu->delta,groups,words);
            auto map=gpu->download(0,4*(words+groups));
            auto flags=static_cast<const UINT*>(map.data)+words;
            diff|=std::any_of(flags,flags+groups,[](UINT v) { return v!=0; });
            std::memcpy(dest+pos,map.data,n);
            pos+=n;
        }
        if (!temporary.empty()) prediction.swap(temporary);
        changed=diff;
        return true;
    } catch (...) { return false; }
}

bool zstdgpu::matches(const Bytes& bytes,const Config& cfg,const Visitor& visit) {
    if (!cfg.n || bytes.size()<cfg.n || cfg.n>UINT32_MAX/4 ||
        !cfg.words() || cfg.words()>UINT32_MAX/4 || (uint64_t(cfg.n)+255)/256>65535)
        return false;
    try {
        auto gpu=engine();
        if (!gpu) return false;
        std::lock_guard<std::mutex> lock(gpu->gate);
        gpu->upload(gpu->input[0],bytes.data(),cfg.n);
        gpu->reserve(0,4*cfg.words());
        gpu->reserve(1,4*cfg.n);
        constexpr UINT clear[4]{};
        gpu->ctx->ClearUnorderedAccessViewUint(gpu->zstdTableUav(cfg.words()),clear);
        UINT groups=(cfg.n+255)/256;
        gpu->dispatch(gpu->buildIndex,groups,cfg.n,cfg.first,cfg.depth,cfg.maxMatch);
        gpu->dispatch(gpu->findMatches,groups,cfg.n,cfg.first,cfg.depth,cfg.maxMatch);
        auto map=gpu->download(1,4*cfg.n);
        return visit(static_cast<const uint32_t*>(map.data));
    } catch (...) { return false; }
}
}

namespace shlearn {
int fit(const Bins& data,Weight* result,int rounds,double& gpuMS) {
    try {
        auto gpu=engine();
        if (!gpu || !result || rounds<1) return 1;
        const Plan plan(data);
        if (!plan.total) return 2;
        std::lock_guard<std::mutex> lock(gpu->gate);
        auto& rows=gpu->input[0];
        rows.reserve(gpu->device.Get(),plan.total*sizeof(Row),D3D11_BIND_SHADER_RESOURCE);
        {
            Mapping map(gpu->ctx.Get(),rows.data.Get(),D3D11_MAP_WRITE_DISCARD);
            Plan::copyRows(data,map.data);
        }
        const UINT groups=UINT(plan.jobs.size());
        gpu->upload(gpu->jobs,plan.jobs.data(),groups*sizeof(Job));
        gpu->upload(gpu->input[2],plan.spans,sizeof(plan.spans));
        gpu->reserve(0,groups*272*sizeof(float));
        gpu->reserve(1,contexts*16*sizeof(int32_t));
        if (gpu->disjoint) {
            gpu->ctx->Begin(gpu->disjoint.Get());
            gpu->ctx->End(gpu->start.Get());
        }
        for (int i=0;i<rounds;i++) {
            gpu->dispatch(gpu->accumulate,groups,i,0,0,0,gpu->jobs.input.Get());
            gpu->dispatch(gpu->solve,contexts,i,0,0,0,gpu->jobs.input.Get());
        }
        if (gpu->disjoint) {
            gpu->ctx->End(gpu->stop.Get());
            gpu->ctx->End(gpu->disjoint.Get());
        }
        auto map=gpu->download(1,contexts*16*sizeof(int32_t));
        auto coeff=static_cast<const int32_t*>(map.data);
        for (unsigned i=0;i<contexts*16;++i) if (coeff[i]<-3072 || coeff[i]>3072) return 4;
        for (unsigned i=0;i<contexts;++i)
            for (unsigned j=0;j<16;++j) result[i].w[j]=int16_t(coeff[16*i+j]);
        gpuMS=gpu->elapsed();
        return 0;
    } catch (...) { return 3; }
}
}

namespace shpyr {
int init(const Model& model) {
    try {
        auto gpu=engine();
        if (!gpu) return 1;
        std::lock_guard<std::mutex> lock(gpu->gate);
        gpu->modelReady=false;
        gpu->upload(gpu->weights,&model,sizeof(model));
        gpu->modelReady=true;
        return 0;
    } catch (...) { return 2; }
}

int eval(const int8_t* features,int16_t* logits,int n) {
    if (n<0 || n>131072 || (n && (!features || !logits))) return 1;
    if (!n) return 0;
    try {
        auto gpu=engine();
        if (!gpu) return 2;
        std::lock_guard<std::mutex> lock(gpu->gate);
        if (!gpu->modelReady) return 2;
        gpu->upload(gpu->input[0],features,n*inputs);
        const UINT bytes=UINT(n)*outputs*sizeof(int16_t);
        gpu->reserve(0,bytes);
        gpu->dispatch(gpu->infer,(n+7)/8,n);
        auto map=gpu->download(0,bytes);
        std::memcpy(logits,map.data,bytes);
        return 0;
    } catch (...) { return 3; }
}
}
