// MPR1 stores PNG row choices, original RFC 1951 code-tree headers, block
// boundaries and corrections to the deterministic match predictor. Integers
// are little-endian except the original four zlib trailer bytes.
namespace mica_png {
constexpr U mpr=0x3152504du, prefixBytes=32, blockBytes=16;
constexpr U maxReplayBlock=16u<<20, maxReplayEdits=1u<<20;
enum ReplayError : U { malformed=20, notSupported, mismatch, noSpace };
struct Slice { U status,pixelOffset,recipeOffset,recipeBytes; };
struct Profile { U matches,shorts,nonRun,other; };
struct Portion { U first,previous,bytes,offset; };
constexpr U partitions=8;
__device__ __forceinline__ Block partOf(Block r,U i){
    U width=(r.limit-r.source+partitions-1)/partitions;
    U start=r.source+width*i;
    r.source=start<r.limit?start:r.limit;
    if(r.source+width<r.limit)r.limit=r.source+width;
    return r;
}
__device__ __forceinline__ void put32(Byte* dst,U v){
    dst[0]=Byte(v);dst[1]=Byte(v>>8);dst[2]=Byte(v>>16);dst[3]=Byte(v>>24);
}
__device__ __forceinline__ U packModel(Forecast f){
    return f.kind|(f.depth<<4)|(f.lazy<<12)|(f.level<<24);
}
__device__ __forceinline__ Forecast unpackModel(U v){
    return {v&15,(v>>4)&255,(v>>12)&4095,v>>24};
}
__device__ __forceinline__ bool known(Forecast f){
    return (f.kind==0||f.kind==1||f.kind==3||f.kind==6)&&f.depth<=64&&
           (f.lazy==0||f.lazy==16||f.lazy==259)&&(f.level==6||f.level==9);
}
__device__ __forceinline__ U bytesFor(U v){
    return v<128?1:v<(1u<<14)?2:v<(1u<<21)?3:v<(1u<<28)?4:5;
}
__device__ __forceinline__ void putVar(Byte* p,U v){
    while(v>=128){*p++=Byte(v|128);v>>=7;}
    *p=Byte(v);
}
// A single difference names the actual token, not a modified bit prefix.
// The match length is normally implied by its distance: walk the common
// prefix in the recovered bytes. Only non-maximal matches need it explicitly.
template<bool write>
__device__ Portion differences(const Byte* raw,U size,const U* tokens,const U* predicted,
                               U lazy,Block r,Byte* dest,U previous){
    U lane=threadIdx.x&31,total=0,first=all;
    for(U begin=r.source;begin<r.limit;begin+=32){
        U p=begin+lane;
        U truth=p<r.limit?tokens[p]:all;
        bool different=truth!=all&&truth!=forecast(predicted,p,size,lazy);
        U mask=__ballot_sync(all,different);
        if(!mask)continue;
        if(!write&&first==all)first=begin+__ffs(mask)-1;
        U earlier=mask&((1u<<lane)-1);
        U last=earlier?begin+32-__clz(earlier):previous;
        U delta=((p-last)<<1)|U(truth!=0);
        U width=bytesFor(delta);
        U dist=truth&65535,len=((truth>>16)&32767)+2;
        bool explicitLength=false;
        if(different&&truth){
            explicitLength=(truth>>31)||(len<258&&p+len<size&&raw[p+len]==raw[p-dist+len]);
        }
        U bytes=different?width+(truth?2+U(explicitLength):0):0;
        U sum=inclusive(bytes);
        if(write&&different){
            Byte* ptr=dest+total+sum-bytes;
            putVar(ptr,delta);
            if(truth){
                ptr+=width;
                U value=(dist-1)|(U(explicitLength)<<15);
                ptr[0]=Byte(value);ptr[1]=Byte(value>>8);
                if(explicitLength)ptr[2]=Byte(len-3);
            }
        }
        previous=begin+32-__clz(mask);
        total+=from(sum,31);
    }
    return {first,previous,total,0};
}
// The second checksum covers the exact compressed stream, including its
// final partial byte. The zlib trailer independently checks the plaintext.
__device__ U checksum(const Byte* p,U bytes,U* scratch){
    U lane=threadIdx.x;
    D a=0,b=0;
    for(U i=lane;i<bytes;i+=256){
        U v=p[i];a+=v;b+=D(bytes-i)*v;
    }
    U x=U(a%65521),y=U(b%65521);
    #pragma unroll
    for(U i=16;i;i>>=1){
        x+=__shfl_xor_sync(all,x,i);
        y+=__shfl_xor_sync(all,y,i);
    }
    if(!(lane&31)){scratch[lane/32]=x;scratch[8+lane/32]=y;}
    __syncthreads();
    U value=0;
    if(!lane){
        x=1;y=bytes;
        for(int i=0;i<8;++i){x+=scratch[i];y+=scratch[i+8];}
        value=(x%65521)|((y%65521)<<16);
    }
    __syncthreads();
    return value;
}
}

extern "C" __global__ void mica_png_select(const unsigned* keep,mica_png::Status* status,unsigned count){
    unsigned i=blockIdx.x*blockDim.x+threadIdx.x;
    if(i<count&&!keep[i]&&!status[i].code)status[i].code=mica_png::notSupported;
}
extern "C" __global__ void mica_png_profile(const mica_png::Job* jobs,const unsigned* tokens,
        const mica_png::Status* status,mica_png::Profile* stats,unsigned count){
    using namespace mica_png;
    U id=blockIdx.x/128;
    if(id>=count||status[id].code)return;
    Job j=jobs[id];
    U matches=0,shorts=0,nonRun=0;
    for(U p=(blockIdx.x%128)*blockDim.x+threadIdx.x;p<j.size;p+=blockDim.x*128){
        U truth=tokens[j.output+p];
        if(!truth||truth==mica_png::all)continue;
        ++matches;
        shorts+=((truth>>16)&32767)<4;
        nonRun+=(truth&65535)!=1;
    }
    for(U d=16;d;d>>=1){
        matches+=__shfl_down_sync(mica_png::all,matches,d);
        shorts+=__shfl_down_sync(mica_png::all,shorts,d);
        nonRun+=__shfl_down_sync(mica_png::all,nonRun,d);
    }
    if(!(threadIdx.x&31)&&matches){
        atomicAdd(&stats[id].matches,matches);
        atomicAdd(&stats[id].shorts,shorts);
        atomicAdd(&stats[id].nonRun,nonRun);
    }
}
extern "C" __global__ void mica_png_model(const unsigned char* idat,const mica_png::Job* jobs,
        const mica_png::Profile* stats,mica_png::Forecast* models,unsigned count){
    using namespace mica_png;
    U id=blockIdx.x*blockDim.x+threadIdx.x;
    if(id>=count)return;
    Profile s=stats[id];
    U flevel=idat[jobs[id].input+1]>>6;
    U kind=!s.matches?0:!s.nonRun?1:s.shorts*5>s.matches?3:6;
    U level=flevel==3?9:6;
    models[id]={kind,level==9?32u:16u,kind<3||flevel==0?0u:level==9?259u:16u,level};
}
extern "C" __global__ void mica_png_cost(const unsigned char* idat,const mica_png::Job* jobs,
        const unsigned char* raw,const unsigned* tokens,const unsigned* predicted,const mica_png::Block* blocks,
        mica_png::Status* status,const mica_png::Forecast* models,unsigned* lengths,mica_png::Portion* parts,unsigned count){
    using namespace mica_png;
    U id=blockIdx.x/128;
    if(id>=count||blockDim.x!=32*partitions)return;
    __shared__ Portion summaries[partitions];
    __shared__ U invalid;
    if(!threadIdx.x)invalid=atomicAdd(&status[id].code,0u);
    __syncthreads();
    if(invalid)return;
    U warp=threadIdx.x>>5,lane=threadIdx.x&31;
    Job j=jobs[id];
    Stream stream{idat+j.input+2,j.bytes-6};
    for(U k=blockIdx.x%128;k<status[id].count;k+=128){
        Block r=blocks[j.index+k];
        if(r.limit-r.source>maxReplayBlock){
            if(!threadIdx.x)atomicCAS(&status[id].code,0u,U(notSupported));
            return;
        }
        bool need=(stream.peek(r.begin)&6)&&models[id].kind;
        if(need){
            Block part=partOf(r,warp);
            Portion s=differences<false>(raw+j.output,j.size,tokens+j.output,predicted+j.output,
                                         models[id].lazy,part,nullptr,part.source);
            if(!lane)summaries[warp]=s;
        }
        __syncthreads();
        if(!threadIdx.x){
            U previous=r.source,cost=0;
            if(need)for(U i=0;i<partitions;++i){
                Portion s=summaries[i];
                parts[(j.index+k)*partitions+i]={0,previous,0,cost};
                if(s.bytes){
                    cost+=s.bytes-bytesFor((s.first-partOf(r,i).source)*2)+bytesFor((s.first-previous)*2);
                    previous=s.previous;
                }
            }
            if(cost>maxReplayEdits)atomicCAS(&status[id].code,0u,U(notSupported));
            else lengths[j.index+k]=((r.body-r.begin+7)>>3)+cost;
        }
        __syncthreads();
    }
}
extern "C" __global__ void mica_png_layout(const mica_png::Job* jobs,const mica_png::Plane* planes,
        mica_png::Status* status,unsigned* offsets,mica_png::Slice* slices,unsigned count){
    using namespace mica_png;
    U id=blockIdx.x*blockDim.x+threadIdx.x;
    if(id>=count)return;
    Job j=jobs[id];Plane p=planes[id];
    U n=status[id].count;
    D size=prefixBytes+p.height+D(n)*blockBytes;
    if(!status[id].code){
        for(U k=0;k<n;++k){
            size+=offsets[j.index+k];
            offsets[j.index+k]=U(size);
        }
        if(size>(1u<<29))status[id].code=noSpace;
    }
    slices[id]={status[id].code,p.pixels,0,status[id].code?0u:U(size)};
}
extern "C" __global__ void mica_png_offsets(mica_png::Slice* slices,unsigned* total,unsigned count){
    using namespace mica_png;
    if(blockIdx.x||threadIdx.x)return;
    U offset=0;
    for(U id=0;id<count;++id){
        if(slices[id].recipeBytes>(1u<<29)-offset){
            slices[id].status=noSpace;slices[id].recipeBytes=0;
        }
        slices[id].recipeOffset=offset;offset+=slices[id].recipeBytes;
    }
    *total=offset;
}
extern "C" __global__ void mica_png_header(const unsigned char* idat,const mica_png::Job* jobs,
        const mica_png::Plane* planes,const unsigned char* filters,const mica_png::Status* status,
        const mica_png::Forecast* models,const mica_png::Slice* slices,unsigned char* recipes,unsigned count){
    using namespace mica_png;
    U id=blockIdx.x,lane=threadIdx.x;
    if(id>=count||blockDim.x!=256||slices[id].status)return;
    Job j=jobs[id];Plane p=planes[id];
    const Byte* z=idat+j.input;
    Byte* out=recipes+slices[id].recipeOffset;
    __shared__ U sums[16];
    U digest=checksum(z,j.bytes,sums);
    if(!lane){
        put32(out,mpr);put32(out+4,j.bytes);put32(out+8,j.size);
        put32(out+12,status[id].count);put32(out+16,packModel(models[id]));
        U used=status[id].bits&7,pad=used?z[j.bytes-5]&(~0u<<used):0;
        put32(out+20,z[0]|U(z[1])<<8|pad<<16);
        put32(out+24,load32(z+j.bytes-4));put32(out+28,digest);
    }
    for(U y=lane;y<p.height;y+=256)out[prefixBytes+y]=filters[p.filters+y];
}
extern "C" __global__ void mica_png_record(const unsigned char* idat,const mica_png::Job* jobs,
        const mica_png::Plane* planes,const unsigned char* raw,const unsigned* tokens,const unsigned* predicted,
        const mica_png::Block* blocks,const mica_png::Status* status,const mica_png::Forecast* models,
        const unsigned* offsets,const mica_png::Portion* parts,const mica_png::Slice* slices,unsigned char* recipes,unsigned count){
    using namespace mica_png;
    U id=blockIdx.x/128,lane=threadIdx.x,warp=lane>>5;
    if(id>=count||slices[id].status||blockDim.x!=32*partitions)return;
    Job j=jobs[id];
    U n=status[id].count,head=prefixBytes+planes[id].height;
    Stream stream{idat+j.input+2,j.bytes-6};
    Byte* out=recipes+slices[id].recipeOffset;
    for(U k=blockIdx.x%128;k<n;k+=128){
        Block r=blocks[j.index+k];
        U off=k?offsets[j.index+k-1]:head+n*blockBytes;
        U header=r.body-r.begin,bytes=(header+7)>>3;
        if(!lane){
            Byte* desc=out+head+k*blockBytes;
            put32(desc,r.end);put32(desc+4,r.limit);put32(desc+8,header);put32(desc+12,offsets[j.index+k]);
        }
        for(U i=lane;i<bytes;i+=32*partitions){
            U v=stream.peek(r.begin+i*8);
            if(i+1==bytes&&(header&7))v=low(v,header&7);
            out[off+i]=Byte(v);
        }
        if((stream.peek(r.begin)&6)&&models[id].kind){
            Portion seg=parts[(j.index+k)*partitions+warp];
            differences<true>(raw+j.output,j.size,tokens+j.output,predicted+j.output,
                              models[id].lazy,partOf(r,warp),out+off+bytes+seg.offset,seg.previous);
        }
    }
}
