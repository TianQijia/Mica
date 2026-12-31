// Recover DEFLATE decisions from the uncompressed scanlines. The predictor
// is deterministic, independent of upload order, and every disagreement is
// represented in original token coordinates in the replay recipe.
namespace mica_png {
using S=unsigned short;
constexpr U stripe=32768, buckets=8192;
struct Forecast { U kind,depth,lazy,level; };
__device__ __forceinline__ U rankKey(const Byte* p,U left,U level){
    if(left<3)return 0;
    U shift=level==9?6:5;
    U hash=(U(p[0])<<(2*shift))^(U(p[1])<<shift)^U(p[2]);
    return (hash^(hash>>13))&(buckets-1);
}
__device__ __forceinline__ U load32(const Byte* p){
    return p[0]|U(p[1])<<8|U(p[2])<<16|U(p[3])<<24;
}
__device__ __forceinline__ U key(const Byte* p,U left,U minMatch){
    if(left<minMatch)return 0;
    U v=p[0]|U(p[1])<<8|U(p[2])<<16;
    if(minMatch>=6)v^=(p[3]|U(p[4])<<8|U(p[5])<<16)*0x9e3779b1u;
    v*=0x85ebca77u;v^=v>>16;
    return v&(buckets-1);
}
__device__ __forceinline__ U common(const Byte* a,const Byte* b,U len){
    U n=0;
    while(n+4<=len){
        U diff=load32(a+n)^load32(b+n);
        if(diff)return n+(U(__ffs(diff)-1)>>3);
        n+=4;
    }
    while(n<len&&a[n]==b[n])++n;
    return n;
}
// Prefix offset in the global tail table. Each interval of L bytes reserves
// one full stripe for the last partial stripe of the preceding image.
__device__ __forceinline__ U stripeOffset(Job j,U i){return (j.output>>15)+i;}
}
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
        U item=0;
        // Predict long zero spans cheaply. A false positive is encoded by
        // exactly the same correction mechanism as a missed dictionary hit.
        if(model.kind&&p&&p+258<=j.size&&!src[p]&&!src[p-1]&&
           !(load32(src+p)|load32(src+p+4)|load32(src+p+12)|load32(src+p+29)|
             load32(src+p+63)|load32(src+p+127)|load32(src+p+193)|load32(src+p+254))){
            item=1u|(255u<<15)|(256u<<23);
        }else if(model.kind==1&&p&&p+3<=j.size){
            U len=common(src+p,src+p-1,j.size-p<258?j.size-p:258);
            if(len>=3)item=((len-3)<<15)|1;
        }else if(model.kind>=3&&p+model.kind<=j.size){
            U v=prior[p];
            U base=p&~(stripe-1);
            U limit=p>32506?p-32506:1;
            U maxlen=j.size-p<258?j.size-p:258;
            U best=model.kind-1;
            U chain=model.level==9?4096:128,nice=model.level==9?258:128;
            U current=ranks[p],reduced=0;
            for(U depth=0;depth<model.depth;++depth){
                if(!v){
                    if(!base||base<=limit)break;
                    U hash=key(src+p,j.size-p,model.kind);
                    U key3=rankKey(src+p,j.size-p,model.level);
                    base-=stripe;
                    v=carry[(base>>15)*mica_png::buckets+hash];
                    current+=carried[(base>>15)*mica_png::buckets+key3];
                    if(!v)break;
                }
                U q=base+v-1;
                if(q<limit)break;
                v=prior[q];
                if(src[p+best]!=src[q+best])continue;
                U n=common(src+p,src+q,maxlen);
                if(n>best){
                    U order=current-ranks[q];
                    if(order>chain)break;
                    best=n;
                    if(n>3||p-q<=4096){
                        item=((n-3)<<15)|(p-q);
                        if(order<=chain/4)reduced=n-2;
                    }
                    if(n==maxlen||n>=nice)break;
                }
            }
            item|=reduced<<23;
        }
        predicted[j.output+p]=item;
    }
}
namespace mica_png {
__device__ __forceinline__ U choose(U cur,U next,U lazy){
    if(!(cur&32767))return 0;
    U len=((cur>>15)&255)+3;
    U future=!(next&32767)?0:len>=(lazy==16?8u:32u)?(next>>23)+2:((next>>15)&255)+3;
    return len>=lazy||len>=future?((len-2)<<16)|(cur&32767):0;
}
__device__ __forceinline__ U forecast(const U* predicted,U p,U size,U lazy){
    return choose(predicted[p],p+1<size?predicted[p+1]:0,lazy);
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
