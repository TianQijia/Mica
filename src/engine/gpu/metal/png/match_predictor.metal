// Two threadgroups per 32 KiB stripe build predecessor links and ranks.
// The most recent position of every bucket is also kept for the next stripe.
struct mica_png_linksArgs {
    device const uchar* raw;
    device const mica_png::Job* jobs;
    device const mica_png::Forecast* forecasts;
    device ushort* prev;
    device ushort* tails;
    device ushort* rank;
    device ushort* prefix;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_links) {
    auto [raw, jobs, forecasts, prev, tails, rank, prefix, count] = args;
    using namespace mica_png;
    const U parts=groupCount/count/2;
    const U id=gid/2/parts,lane=tid&31;
    if (id>=count) return;
    Job j=jobs[id];
    U kind=forecasts[id].kind,level=forecasts[id].level;
    if (kind<3) return;
    device const Byte* src=raw+j.output;
    const bool order=gid&1;
    device S* output=(order?rank:prev)+j.output;
    device S* ends=order?prefix:tails;
    threadgroup S cursor[mica_png::buckets];
    // The final matching lane in each SIMD group publishes a summary.
    // Follow these short lists to account for other groups in the tile.
    threadgroup atomic_uint heads[1024];
    threadgroup uint list[256];
    for(U i=tid;i<1024;i+=groupSize) metal::atomic_store_explicit(heads+i,0u,memory_order_relaxed);
    for (U s=(gid>>1)%parts;s*stripe<j.size;s+=parts) {
        U start=s*stripe,end=min(j.size-start,stripe);
        for (U i=tid;i<mica_png::buckets;i+=groupSize) cursor[i]=0;
        metal::threadgroup_barrier(mem_flags::mem_threadgroup);
        for (U offset=0;offset<end;offset+=groupSize) {
            U pos=offset+tid, at=start+pos;
            U hash=pos>=end?0:order?rankKey(src+at,j.size-at,level):key(src+at,j.size-at,kind);
            U group=peersOf<13>(hash);
            U before=group&((1u<<lane)-1);
            U bucket=hash&1023;
            if (lane==31-clz(group)) {
                U prevHead=metal::atomic_exchange_explicit(heads+bucket,tid+1,memory_order_relaxed);
                list[tid]=(hash<<19)|(popcount(group)<<11)|prevHead;
            }
            U value=order?cursor[hash]+popcount(before):before?pos-lane+32-clz(before):U(cursor[hash]);
            metal::threadgroup_barrier(mem_flags::mem_threadgroup);
            U head=metal::atomic_load_explicit(heads+bucket,memory_order_relaxed),node=head;
            bool last=true;
            while (node) {
                U i=node-1, entry=list[i];
                if ((entry>>19)==hash) {
                    last &= i<=tid;
                    if(i<tid-lane) value=order?value+((entry>>11)&63):max(value,offset+i+1);
                }
                node=entry&2047;
            }
            metal::threadgroup_barrier(mem_flags::mem_threadgroup);
            if (last) cursor[hash]=S((order?value:pos)+1);
            if (head==tid+1) metal::atomic_store_explicit(heads+bucket,0u,memory_order_relaxed);
            if (pos<end) output[at]=S(value);
            metal::threadgroup_barrier(mem_flags::mem_threadgroup);
        }
        if (start+stripe<j.size) {
            U base=(stripeOffset(j,id)+s)*mica_png::buckets;
            for (U i=tid;i<mica_png::buckets;i+=groupSize) ends[base+i]=cursor[i];
        }
        metal::threadgroup_barrier(mem_flags::mem_threadgroup);
    }
}
// Resolve a stripe's first reference to the preceding stripe once, before
// the parallel chain walks. A zero distance means no reachable predecessor.
struct mica_png_distancesArgs {
    device const uchar* raw;
    device const mica_png::Job* jobs;
    device const mica_png::Forecast* forecasts;
    device ushort* prior;
    device const ushort* tails;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_distances) {
    auto [raw,jobs,forecasts,prior,tails,count]=args;
    using namespace mica_png;
    const U parts=groupCount/count, id=gid/parts;
    U kind=forecasts[id].kind;
    if (kind<3) return;
    Job j=jobs[id];
    for (U p=(gid%parts)*groupSize+tid;p<j.size;p+=groupSize*parts) {
        U v=prior[j.output+p], base=p&~(stripe-1);
        if (!v && base && p+kind<=j.size) {
            U hash=key(raw+j.output+p,j.size-p,kind);
            base-=stripe;
            v=tails[(stripeOffset(j,id)+(base>>15))*mica_png::buckets+hash];
        }
        U q=base+v-1;
        prior[j.output+p]=v && q && p-q<=32506 ? S(p-q) : 0;
    }
}
struct mica_png_predictArgs {
    device const uchar* raw;
    device const mica_png::Job* jobs;
    device const mica_png::Forecast* forecasts;
    device const ushort* prev;
    device const ushort* tails;
    device const ushort* rank;
    device const ushort* prefix;
    device uint* predicted;
    device const uint* truth;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_predict) {
    auto [raw, jobs, forecasts, prev, tails, rank, prefix, predicted, truth, count] = args;
    using namespace mica_png;
    const U parts=groupCount/count;
    U id=gid/parts,lane=tid;
    if(id>=count)return;
    Job j=jobs[id];
    Forecast model=forecasts[id];
    if(!model.kind)return;
    device const Byte* src=raw+j.output;
    device const S* prior=prev+j.output;
    device const S* carry=tails+stripeOffset(j,id)*mica_png::buckets;
    device const S* carried=prefix+stripeOffset(j,id)*mica_png::buckets;
    device const S* ranks=rank+j.output;
    for(U p=(gid%parts)*groupSize+lane;p<j.size;p+=groupSize*parts){
        if(truth&&p&&truth[j.output+p]==mica_png::all&&truth[j.output+p-1]==mica_png::all)continue;
        predicted[j.output+p]=predictToken(j,model,p,src,prior,carry,carried,ranks);
    }
}
// Collapse a window to final decisions before recycling its dictionary.
// The 258 bytes of lookahead belong to the next window, not this output.
struct mica_png_resolve_tokensArgs {
    device const uint* predicted;
    device const mica_png::Forecast* model;
    alignas(8) uint start;
    alignas(8) uint count;
    alignas(8) uint size;
    device uint* output;
};
GSC_KERNEL(mica_png_resolve_tokens) {
    auto [predicted, model, start, count, size, output] = args;
    using namespace mica_png;
    if(!model->kind)return;
    for(U i=gid*groupSize+tid;i<count;i+=groupCount*groupSize)
        output[i]=forecast(predicted,start+i,size,model->lazy);
}
