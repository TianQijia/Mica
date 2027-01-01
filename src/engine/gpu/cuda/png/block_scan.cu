// Optional parallel discovery of dynamic block headers. Nothing reaches
// output until exact bit offsets form a complete BFINAL-terminated chain.
namespace mica_png {
struct Candidate { U job,bit; };
__device__ __forceinline__ U weight(U len){return (128u>>len)&127u;}
__device__ __forceinline__ bool possible(U a,U b,U c,U shift){
    U h=a>>shift;
    if((h&6)!=4||((h>>3)&31)>29||((h>>8)&31)>29)return false;
    const U n=4+((h>>13)&15);
    U l=__funnelshift_r(a,b,shift+17);
    U r=__funnelshift_r(b,c,shift+15);
    U sum=0;
    #pragma unroll
    for(U i=0;i<10;++i)sum+=i<n?weight((l>>(3*i))&7):0;
    #pragma unroll
    for(U i=0;i<9;++i)sum+=i+10<n?weight((r>>(3*i))&7):0;
    return sum==128;
}
}
// grid.x = N*128. All histograms and result counters start at zero.
extern "C" __global__ void mica_png_scan(const unsigned char* idat,const mica_png::Job* jobs,
        mica_png::Candidate* results,unsigned* counts,unsigned maxCandidates,unsigned count){
    using namespace mica_png;
    U jobId=blockIdx.x/128;
    if(jobId>=count)return;
    Job j=jobs[jobId];
    if(j.bytes<8||j.bytes>(1u<<29)||j.input>mica_png::all-j.bytes)return;
    Stream s{idat+j.input+2,j.bytes-6};
    for(U byte=(blockIdx.x%128)*blockDim.x+threadIdx.x;byte<s.n;byte+=blockDim.x*128){
        U a=s.word(byte),b=s.word(byte+4),c=s.word(byte+8);
        U mask=!byte?1:0;
        #pragma unroll 2
        for(U k=0;k<8;++k)if(possible(a,b,c,k))mask|=1u<<k;
        if(mask){
            U at=atomicAdd(counts,__popc(mask));
            while(mask){
                if(at<maxCandidates)results[at]={jobId,8*byte+U(__ffs(mask)-1)};
                ++at;mask&=mask-1;
            }
        }
    }
}
extern "C" __global__ void mica_png_validate(const unsigned char* idat,const mica_png::Job* jobs,
        const mica_png::Candidate* candidates,mica_png::Candidate* accepted,
        unsigned* counts,unsigned maxCandidates,unsigned maxAccepted){
    using namespace mica_png;
    if(blockIdx.x>=counts[0]||blockIdx.x>=maxCandidates||blockDim.x!=32)return;
    Candidate c=candidates[blockIdx.x];
    Job j=jobs[c.job];
    Stream s{idat+j.input+2,j.bytes-6};
    U bit=c.bit+3;
    if(bit>s.limit())return;
    __shared__ Tables t;
    if(c.bit!=0&&!t.prepare(s,2,bit))return;
    if(!threadIdx.x){
        U at=atomicAdd(counts+1,1u);
        if(at<maxAccepted)accepted[at]=c;
    }
}
namespace mica_png {
// Each block is parsed independently of its 32 KiB LZ history. Its densely
// packed tokens are written to pages before its true output offset is known.
constexpr U pageSize=512;
constexpr U staged=0xfffffff0u;
// Describe a stored DEFLATE block with one page. Expand it only after
// the full chain of block boundaries and output lengths is validated.
constexpr U literalPage=0xffffffffu;
struct Page {
    U node,position,count,unused;
    U token[pageSize];
};
struct Node {
    U job,begin,body,end,bytes,tokens,chain,offset;
};
struct Stash {
    Page* pages;
    U* counts;
    U node,capacity;
    U current=all,used=0;
    __device__ void finish(){
        if(!threadIdx.x&&current!=all)pages[current].count=used;
    }
    __device__ U submit(U pos,U begin,U length,U code,U dist,U token){
        U lane=threadIdx.x;
        U mask=__ballot_sync(all,length!=0),add=__popc(mask);
        if(!mask)return ok;
        if(current==all||used+add>pageSize){
            finish();
            current=from(!lane?atomicAdd(counts+2,1u):0,0);
            if(current>=capacity)return indexFull;
            if(!lane){
                pages[current].node=node;
                pages[current].position=pos;
                pages[current].count=0;
            }
            used=0;
        }
        if(length)pages[current].token[used+__popc(mask&((1u<<lane)-1))]=dist?token:code;
        used+=add;
        return ok;
    }
};
}
// grid.x = accepted headers, block.x = 32. A non-dynamic block following a
// dynamic one is parsed by the preceding warp. Ignore failed hypotheses.
extern "C" __global__ void mica_png_parse(const unsigned char* idat,const mica_png::Job* jobs,
        const mica_png::Candidate* accepted,mica_png::Node* nodes,mica_png::Page* pages,
        unsigned* buckets,unsigned* counts,unsigned maxNodes,unsigned maxPages){
    using namespace mica_png;
    if(blockIdx.x>=counts[1]||blockIdx.x>=maxNodes||blockDim.x!=32)return;
    Candidate c=accepted[blockIdx.x];
    Job j=jobs[c.job];
    Stream s{idat+j.input+2,j.bytes-6};
    U node=blockIdx.x,bit=c.bit,lane=threadIdx.x,budget=65536;
    __shared__ Tables t;
    for(U part=0;part<2048&&bit<=s.limit()&&s.limit()-bit>=3;++part){
        U h=s.peek(bit),kind=(h>>1)&3,begin=bit;
        if(kind==3||(part&&kind==2))break;
        if(part){
            node=counts[1]+from(!lane?atomicAdd(counts+3,1u):0,0);
            if(node>=maxNodes)return;
        }
        if(!lane)nodes[node].offset=mica_png::all;
        bit+=3;
        U body,pos=0,nt=0;
        Stash writer{pages,counts,node,maxPages};
        if(kind==0){
            bit=(bit+7)&~7u;
            if(s.limit()-bit<32)return;
            U f=s.word(bit/8);
            bit+=32;body=bit;nt=pos=f&65535;
            if((f>>16)!=(nt^65535u)||nt>j.size||s.limit()-bit<nt*8)return;
            if(!budget)return;
            --budget;
            if(nt){
                U page=from(!lane?atomicAdd(counts+2,1u):0,0);
                if(page>=maxPages)return;
                if(!lane){
                    pages[page].node=node;
                    pages[page].position=0;
                    pages[page].count=literalPage;
                }
            }
            bit+=8*nt;
        }else{
            if(!t.prepare(s,kind,bit))return;
            body=bit;
            if(decode(t,s,bit,j.size,pos,nt,budget,writer)!=ok)return;
        }
        writer.finish();
        if(!lane){
            U link=atomicExch(buckets+((j.input+(begin>>3))>>8),node);
            nodes[node]={c.job,begin,body,bit,pos,nt,link,mica_png::all};
        }
        if(h&1)break;
        __syncwarp();
    }
}
// One coordinator per stream accepts only adjacent EOB-to-BFINAL chains.
// A missing or over-budget chain leaves the state at zero for direct decode.
extern "C" __global__ void mica_png_chain(const unsigned char* idat,const mica_png::Job* jobs,
        mica_png::Node* nodes,const unsigned* buckets,unsigned* counts,mica_png::Block* blocks,
        mica_png::Status* status,unsigned count){
    using namespace mica_png;
    U id=blockIdx.x;
    if(id>=count||threadIdx.x)return;
    Job j=jobs[id];
    status[id]={0,0,0,0};
    if(j.bytes<8||j.bytes>(1u<<29)||!j.size||j.size>0x40008000u||
       j.input>mica_png::all-j.bytes||j.output>mica_png::all-j.size||j.index>mica_png::all-j.capacity){
        status[id].code=bounds;return;
    }
    const Byte* z=idat+j.input;
    if((z[0]&15)!=8||z[0]>120||(z[1]&32)||((z[0]*256u+z[1])%31)){
        status[id].code=zlibHeader;return;
    }
    Stream s{z+2,j.bytes-6};
    U at=0,pos=0,k=0,total=0;
    while(at<s.limit()&&(!blocks||k<j.capacity)){
        U ref=buckets[(j.input+(at>>3))>>8];
        while(ref!=mica_png::all&&(nodes[ref].job!=id||nodes[ref].begin!=at))ref=nodes[ref].chain;
        if(ref==mica_png::all)break;
        Node& x=nodes[ref];
        if(x.bytes>j.size-pos||x.end<=at||x.end>s.limit())break;
        if(blocks)blocks[j.index+k]={at,x.body,x.end,pos,pos+x.bytes};
        x.offset=pos;
        ++k;pos+=x.bytes;total+=x.tokens;
        bool last=s.peek(at)&1;
        at=x.end;
        if(last){
            if(pos==j.size&&(at+7)/8==s.n){status[id]={staged,k,total,at};return;}
            break;
        }
    }
    atomicAdd(counts+4,1u);
}
// A literal is marked by bit 31. Every other value points to a strictly
// earlier byte of the same file. Overlap collapses to the repeated seed.
extern "C" __global__ void mica_png_expand(const unsigned char* idat,const mica_png::Job* jobs,
        const mica_png::Node* nodes,const mica_png::Page* pages,unsigned* links,
        unsigned* tokens,mica_png::Status* status,const unsigned* counts,unsigned maxPages){
    using namespace mica_png;
    U pg=blockIdx.x,lane=threadIdx.x;
    if(pg>=counts[2]||pg>=maxPages||blockDim.x!=32)return;
    const Page& page=pages[pg];
    if(!page.count)return;
    Node node=nodes[page.node];
    if(node.offset==mica_png::all)return;
    Job j=jobs[node.job];
    if(from(!lane?atomicAdd(&status[node.job].code,0u):0,0)!=staged)return;
    U* out=links+j.output;
    if(tokens)tokens+=j.output;
    U offset=node.offset+page.position;
    if(page.count==literalPage){
        // LEN/NLEN, alignment and the input and output ranges were checked
        // by parse and chain. A zero token denotes a literal, as before.
        const auto* src=idat+j.input+2+(node.body>>3);
        for(U k=lane;k<node.bytes;k+=32){
            if(tokens)tokens[offset+k]=0;
            out[offset+k]=0x80000000u|src[k];
        }
        return;
    }
    U window=256u<<(idat[j.input]>>4);
    for(U i=0;i<page.count;i+=32){
        U n=i+lane,word=n<page.count?page.token[n]:0;
        U dist=word<256?0:word&65535;
        U len=n>=page.count?0:dist?((word>>16)&32767)+2:1;
        U sum=inclusive(len),begin=offset+sum-len;
        if(__any_sync(mica_png::all,dist>begin||dist>window)){
            if(!lane)atomicExch(&status[node.job].code,U(mica_png::distance));
            return;
        }
        if(len){
            if(tokens)tokens[begin]=dist?word:0;
            if(!dist)out[begin]=0x80000000u|word;
            else for(U k=0;k<len;++k)out[begin+k]=begin-dist+(k<dist?k:k%dist);
        }
        offset+=from(sum,31);
    }
}
// Only the owner of a byte updates its link. A device-scope relaxed load
// observes either the previous ancestor or a closer path to the same byte.
// Newly shortened paths are also available to later passes on the stream.
extern "C" __global__ void mica_png_resolve(const mica_png::Job* jobs,unsigned* links,unsigned round,
        unsigned char* filtered,const mica_png::Status* status,unsigned* counts,unsigned count){
    using namespace mica_png;
    U id=blockIdx.x/128;
    if(id>=count||status[id].code!=staged)return;
    Job j=jobs[id];
    U* map=links+j.output;
    bool againNeeded=false;
    for(U p=(blockIdx.x%128)*blockDim.x+threadIdx.x;p<j.size;p+=blockDim.x*128){
        U val=map[p];
        if(val>=0x80000000u){
            if(!round)filtered[j.output+p]=Byte(val);
            continue;
        }
        #pragma unroll 2
        for(int k=0;k<8&&val<0x80000000u;++k)
            val=__nv_atomic_load_n(map+val,__NV_ATOMIC_RELAXED,__NV_THREAD_SCOPE_DEVICE);
        __nv_atomic_store_n(map+p,val,__NV_ATOMIC_RELAXED,__NV_THREAD_SCOPE_DEVICE);
        if(val>=0x80000000u)filtered[j.output+p]=Byte(val);
        else againNeeded=true;
    }
    if(__syncthreads_or(againNeeded)&&!threadIdx.x)atomicExch(counts+5,1u);
}
// One thread finalizes each stream's parallel Adler sums.
extern "C" __global__ void mica_png_check(const unsigned char* idat,const mica_png::Job* jobs,
        const unsigned* sums,mica_png::Status* status,unsigned count){
    using namespace mica_png;
    U id=blockIdx.x*blockDim.x+threadIdx.x;
    if(id>=count||status[id].code!=staged)return;
    Job j=jobs[id];
    const Byte* end=idat+j.input+j.bytes-4;
    U expected=(U(end[0])<<24)|(U(end[1])<<16)|(U(end[2])<<8)|end[3];
    status[id].code=sumValue(sums+4*id,j.size)==expected?ok:adlerMismatch;
}
