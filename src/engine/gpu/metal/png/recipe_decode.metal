// One thread validates the bounded block directory. All byte offsets and
// lengths are checked before any parallel consumer can dereference them.
struct mica_png_openArgs {
    device const uchar* recipes;
    device const mica_png::Slice* slices;
    device const mica_png::Job* jobs;
    device const mica_png::Plane* planes;
    device mica_png::Forecast* models;
    device mica_png::Block* blocks;
    device uint* offsets;
    device uchar* filters;
    device uchar* stream;
    device mica_png::Status* status;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_open) {
    auto [recipes, slices, jobs, planes, models, blocks, offsets, filters, stream, status, count] = args;
    threadgroup uint votes[8];
    using namespace mica_png;
    U id=gid;
    if(id>=count||groupSize!=128)return;
    Slice slice=slices[id];Plane p=planes[id];
    if(!tid){
        models[id]={};
        Status result{};
        result.code=unpack(recipes,slice,jobs[id],p,models+id,blocks,offsets,filters,stream,result);
        status[id]=result;
    }
    syncGroup();
    if(status[id].code)return;
    // Check once per row. A failed item must not enter the filter kernel
    // or ask the predictor to inspect partially initialized scanlines.
    bool invalid=false;
    for(U y=tid;y<p.height;y+=groupSize){
        Byte f=recipes[slice.recipeOffset+prefixBytes+y];
        invalid|=f>4;
        filters[p.filters+y]=f;
    }
    if(groupAny(invalid, votes, tid, groupSize)&&!tid){
        models[id]={};
        status[id].code=pngFilter;
    }
}
struct mica_png_replayArgs {
    device const uchar* recipes;
    device const mica_png::Slice* slices;
    device const mica_png::Job* jobs;
    device const mica_png::Forecast* models;
    device const mica_png::Block* blocks;
    device const uint* offsets;
    device const uchar* raw;
    device const uint* predicted;
    device uint* overrides;
    device uint* stream;
    device mica_png::Status* status;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_replay) {
    auto [recipes, slices, jobs, models, blocks, offsets, raw, predicted, overrides, stream, status, count] = args;
    using namespace mica_png;
    U id=gid/128,lane=laneId();
    if(id>=count||groupSize!=32)return;
    if(from(!lane?addWord(&status[id].code,0u):0,0))return;
    threadgroup Tables t;
    Job j=jobs[id];
    Slice slice=slices[id];
    device const Byte* start=recipes+slice.recipeOffset;
    U n=status[id].count,window=256u<<(start[20]>>4);
    for(U k=gid%128;k<n;k+=128){
        U at=offsets[j.index+k],end=k+1<n?offsets[j.index+k+1]:slice.recipeBytes;
        U result=replay(t,start+at,end-at,blocks[j.index+k],j,models[id],window,
                        raw+j.output,predicted?predicted+j.output:nullptr,overrides+j.output,stream);
        if(result){
            if(!lane)compareWord(&status[id].code,0u,result);
            return;
        }
        syncLanes();
    }
}
struct mica_png_verifyArgs {
    device const uchar* recipes;
    device const mica_png::Slice* slices;
    device const mica_png::Job* jobs;
    device const uint* sums;
    device mica_png::Status* status;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_verify) {
    auto [recipes, slices, jobs, sums, status, count] = args;
    using namespace mica_png;
    U id=gid*groupSize+tid;
    if(id>=count||status[id].code)return;
    Job j=jobs[id];
    U bytes=sumValue(sums+4*id+2,j.bytes);
    U data=sumValue(sums+4*id,j.size);
    device const Byte* recipe=recipes+slices[id].recipeOffset;
    U expected=U(recipe[24])<<24|U(recipe[25])<<16|U(recipe[26])<<8|recipe[27];
    if(bytes!=load32(recipe+28)||data!=expected)status[id].code=adlerMismatch;
}
