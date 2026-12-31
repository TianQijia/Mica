#include "forecast.cuh"
// Grid = 32*N, block = 32. One warp indexes independent 32 KiB stripes.
// The most recent position of every bucket is also kept for the next stripe.
extern "C" __global__ void mica_png_links(const unsigned char* raw,const mica_png::Job* jobs,
        const mica_png::Forecast* forecasts,unsigned short* prev,unsigned short* tails,
        unsigned short* rank,unsigned short* prefix,unsigned count){
    using namespace mica_png;
    U id=blockIdx.x/32,lane=threadIdx.x;
    if(id>=count||blockDim.x!=32)return;
    Job j=jobs[id];
    U kind=forecasts[id].kind,level=forecasts[id].level;
    if(kind<3)return;
    const Byte* src=raw+j.output;
    __shared__ S heads[mica_png::buckets];
    __shared__ S seen[mica_png::buckets];
    for(U s=blockIdx.x%32;s*stripe<j.size;s+=32){
        U start=s*stripe,end=j.size-start<stripe?j.size-start:stripe;
        for(U i=lane;i<mica_png::buckets;i+=32)heads[i]=seen[i]=0;
        __syncwarp();
        // Prefetch four independent key sets before advancing the rolling
        // dictionary. The dependency across iterations is only in shared
        // memory. Scattered input reads no longer serialize each warp step.
        for(U begin=0;begin<end;begin+=128){
            U hashes[4],counts[4];
            #pragma unroll
            for(U slot=0;slot<4;++slot){
                U p=start+begin+slot*32+lane;
                hashes[slot]=p<j.size?key(src+p,j.size-p,kind):0;
                counts[slot]=p<j.size?rankKey(src+p,j.size-p,level):0;
            }
            #pragma unroll
            for(U slot=0;slot<4;++slot){
                U offset=begin+slot*32;
                if(offset>=end)break;
                U p=start+offset+lane,hash=hashes[slot],key3=counts[slot];
                U group=__match_any_sync(mica_png::all,hash);
                U group3=__match_any_sync(mica_png::all,key3);
                U before=group&((1u<<lane)-1);
                U last=before?offset+32-__clz(before):U(heads[hash]);
                U order=seen[key3]+__popc(group3&((1u<<lane)-1));
                __syncwarp();
                if(lane==31-__clz(group))heads[hash]=S(offset+lane+1);
                if(lane==31-__clz(group3))seen[key3]=S(order+1);
                if(p<j.size){prev[j.output+p]=S(last);rank[j.output+p]=S(order);}
                __syncwarp();
            }
        }
        if(start+stripe<j.size){
            U base=(stripeOffset(j,id)+s)*mica_png::buckets;
            for(U i=lane;i<mica_png::buckets;i+=32){
                tails[base+i]=heads[i];
                prefix[base+i]=seen[i];
            }
        }
        __syncwarp();
    }
}
extern "C" __global__ void mica_png_predict(const unsigned char* raw,const mica_png::Job* jobs,
        const mica_png::Forecast* forecasts,const unsigned short* prev,const unsigned short* tails,
        const unsigned short* rank,const unsigned short* prefix,unsigned* predicted,const unsigned* truth,unsigned count){
    using namespace mica_png;
    U id=blockIdx.x/128,lane=threadIdx.x;
    if(id>=count)return;
    Job j=jobs[id];
    Forecast model=forecasts[id];
    if(!model.kind)return;
    const Byte* src=raw+j.output;
    const S* prior=prev+j.output;
    const S* carry=tails+stripeOffset(j,id)*mica_png::buckets;
    const S* carried=prefix+stripeOffset(j,id)*mica_png::buckets;
    const S* ranks=rank+j.output;
    for(U p=(blockIdx.x%128)*blockDim.x+lane;p<j.size;p+=blockDim.x*128){
        if(truth&&p&&truth[j.output+p]==mica_png::all&&truth[j.output+p-1]==mica_png::all)continue;
        predicted[j.output+p]=predictToken(j,model,p,src,prior,carry,carried,ranks);
    }
}
// Collapse a window to final decisions before recycling its dictionary.
// The 258 bytes of lookahead belong to the next window, not this output.
extern "C" __global__ void mica_png_resolve_tokens(const unsigned* predicted,
        const mica_png::Forecast* model,unsigned start,unsigned count,unsigned size,unsigned* output){
    using namespace mica_png;
    if(!model->kind)return;
    for(U i=blockIdx.x*blockDim.x+threadIdx.x;i<count;i+=gridDim.x*blockDim.x)
        output[i]=forecast(predicted,start+i,size,model->lazy);
}

extern "C" __global__ void mica_png_stats(const mica_png::Job* jobs,const unsigned* tokens,
        const unsigned* predicted,unsigned* stats,unsigned count){
    using namespace mica_png;
    U id=blockIdx.x/128;
    if(id>=count)return;
    Job j=jobs[id];
    U local[16]={};
    for(U p=(blockIdx.x%128)*blockDim.x+threadIdx.x;p<j.size;p+=blockDim.x*128){
        U k=j.output+p;
        U answer=tokens[k];
        if(answer==mica_png::all)continue;
        U here=predicted[k],next=p+1<j.size?predicted[k+1]:0;
        U medium=choose(here,next,16),full=choose(here,next,259);
        U length=((answer>>16)&32767)+2;
        local[0]++;
        local[1]+=answer!=0;
        local[2]+=answer&&length<6;
        local[3]+=answer&&length>=64;
        U options[3]={choose(here,next,0),medium,full};
        #pragma unroll
        for(U i=0;i<3;++i){
            U v=options[i];
            local[4+4*i]+=answer!=v;
            local[5+4*i]+=answer!=v&&!answer;
            local[6+4*i]+=answer!=v&&answer&&(v>>16)==(answer>>16);
            local[7+4*i]+=answer!=v&&answer&&(v&65535)==(answer&65535);
        }
    }
    for(U i=0;i<16;++i){
        U v=local[i];
        for(U d=16;d;d>>=1)v+=__shfl_down_sync(mica_png::all,v,d);
        if(!(threadIdx.x&31)&&v)atomicAdd(stats+id*16+i,v);
    }
}
