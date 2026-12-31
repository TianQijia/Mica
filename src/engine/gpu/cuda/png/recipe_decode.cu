// One thread validates the bounded block directory. All byte offsets and
// lengths are checked before any parallel consumer can dereference them.
extern "C" __global__ void mica_png_open(const unsigned char* recipes,const mica_png::Slice* slices,
        const mica_png::Job* jobs,const mica_png::Plane* planes,mica_png::Forecast* models,
        mica_png::Block* blocks,unsigned* offsets,unsigned char* filters,unsigned char* stream,
        mica_png::Status* status,unsigned count){
    using namespace mica_png;
    U id=blockIdx.x;
    if(id>=count||blockDim.x!=128)return;
    Slice slice=slices[id];Plane p=planes[id];
    if(!threadIdx.x){
        models[id]={};
        Status result{};
        result.code=unpack(recipes,slice,jobs[id],p,models+id,blocks,offsets,filters,stream,result);
        status[id]=result;
    }
    __syncthreads();
    if(status[id].code)return;
    // Check once per row. A failed item must not enter the filter kernel
    // or ask the predictor to inspect partially initialized scanlines.
    bool invalid=false;
    for(U y=threadIdx.x;y<p.height;y+=blockDim.x){
        Byte f=recipes[slice.recipeOffset+prefixBytes+y];
        invalid|=f>4;
        filters[p.filters+y]=f;
    }
    if(__syncthreads_or(invalid)&&!threadIdx.x){
        models[id]={};
        status[id].code=pngFilter;
    }
}
extern "C" __global__ void mica_png_replay(const unsigned char* recipes,const mica_png::Slice* slices,
        const mica_png::Job* jobs,const mica_png::Forecast* models,const mica_png::Block* blocks,
        const unsigned* offsets,const unsigned char* raw,const unsigned* predicted,unsigned* overrides,
        unsigned* stream,mica_png::Status* status,unsigned count){
    using namespace mica_png;
    U id=blockIdx.x/128,lane=threadIdx.x;
    if(id>=count||blockDim.x!=32)return;
    if(from(!lane?atomicAdd(&status[id].code,0u):0,0))return;
    __shared__ Tables t;
    Job j=jobs[id];
    Slice slice=slices[id];
    const Byte* start=recipes+slice.recipeOffset;
    U n=status[id].count,window=256u<<(start[20]>>4);
    for(U k=blockIdx.x%128;k<n;k+=128){
        U at=offsets[j.index+k],end=k+1<n?offsets[j.index+k+1]:slice.recipeBytes;
        U result=replay(t,start+at,end-at,blocks[j.index+k],j,models[id],window,
                        raw+j.output,predicted?predicted+j.output:nullptr,overrides+j.output,stream);
        if(result){
            if(!lane)atomicCAS(&status[id].code,0u,result);
            return;
        }
        __syncwarp();
    }
}
extern "C" __global__ void mica_png_verify(const unsigned char* recipes,const mica_png::Slice* slices,
        const mica_png::Job* jobs,const unsigned* sums,
        mica_png::Status* status,unsigned count){
    using namespace mica_png;
    U id=blockIdx.x*blockDim.x+threadIdx.x;
    if(id>=count||status[id].code)return;
    Job j=jobs[id];
    U bytes=sumValue(sums+4*id+2,j.bytes);
    U data=sumValue(sums+4*id,j.size);
    const Byte* recipe=recipes+slices[id].recipeOffset;
    U expected=U(recipe[24])<<24|U(recipe[25])<<16|U(recipe[26])<<8|recipe[27];
    if(bytes!=load32(recipe+28)||data!=expected)status[id].code=adlerMismatch;
}
