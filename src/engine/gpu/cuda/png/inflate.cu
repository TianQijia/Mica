// Standard PNG zlib streams. The wire format here is RFC 1950 / RFC 1951.
// All metadata arrays live on the device. Each input is the concatenation
// of its IDAT payloads, without the PNG chunk headers or CRC fields.
namespace mica_png {
using Byte=unsigned char;
using U=unsigned;
using D=unsigned long long;
constexpr U all=0xffffffffu;
enum Error : U {
    ok, bounds, zlibHeader, blockHeader, huffmanTree, truncated, distance,
    sizeMismatch, adlerMismatch, indexFull, restartRequired, pngFilter,
    again=all
};
struct Job { U input,bytes,output,size,index,capacity; };
// Bit offsets are relative to the first BFINAL bit, after the 2-byte
// zlib header. The header slice [begin,body) is kept verbatim for replay.
// [source,limit) refers to filtered output bytes within this job.
struct Block { U begin,body,end,source,limit; };
struct Status { U code,count,tokens,bits; };
struct Stream {
    const Byte* in;
    U n;
    __device__ U word(U at) const {
        U v=0;
        if(at+4<=n)
            return in[at]|U(in[at+1])<<8|U(in[at+2])<<16|U(in[at+3])<<24;
        #pragma unroll
        for(U i=0;i<4;++i)if(at+i<n)v|=U(in[at+i])<<(8*i);
        return v;
    }
    // At least 24 consecutive bits if present. Missing suffix bits read
    // as zero only for table lookup. Each consumption has a bounds check.
    __device__ U peek(U bit) const {return word(bit>>3)>>(bit&7);}
    __device__ U limit() const {return n*8;}
};
__device__ __forceinline__ U low(U v,U n){return v&((1u<<n)-1);}
__device__ __forceinline__ U from(U v,U lane){return __shfl_sync(all,v,lane);}
__device__ __forceinline__ U inclusive(U v){
    #pragma unroll
    for(U d=1;d<32;d*=2){
        U t=__shfl_up_sync(all,v,d);
        if((threadIdx.x&31)>=d)v+=t;
    }
    return v;
}
template<int root,int n> struct Tree {
    U count[16],first[16],base[16],symbols[n],lookup[1u<<root];
    // Store canonical symbol numbers in increasing length and source order.
    // An empty distance alphabet is allowed only for a literal-only block.
    __device__ bool build(const U* lens,U size,bool alphabet=false,bool empty=false){
        U lane=threadIdx.x;
        if(lane<16)count[lane]=0;
        __syncwarp();
        for(U i=lane;i<size;i+=32){
            U k=lens[i];
            if(k)atomicAdd(&count[k],1u);
        }
        __syncwarp();
        U valid=1;
        if(!lane){
            U code=0,at=0;
            for(U bits=1;bits<=15;++bits){
                first[bits]=code;
                base[bits]=at;
                at+=count[bits];
                code+=count[bits];
                if(code>(1u<<bits))valid=0;
                code*=2;
            }
            if(code!=65536u&&!(empty&&!at)&&!(!alphabet&&at==1&&count[1]))valid=0;
        }
        if(!from(valid,0))return false;
        __syncwarp();
        // One rank calculation per symbol. Groups of 32 advance together.
        // Use lookup[0..15] as cursors until the decode table is built.
        if(lane<16)lookup[lane]=0;
        __syncwarp();
        for(U i=0;i<size;i+=32){
            U len=i+lane<size?lens[i+lane]:0;
            U group=__match_any_sync(all,len);
            U rank=__popc(group&((1u<<lane)-1));
            U leader=__ffs(group)-1;
            U offset=0;
            if(len&&!rank){offset=lookup[len];lookup[len]=offset+__popc(group);}
            offset=from(offset,leader);
            if(len)symbols[base[len]+offset+rank]=i+lane;
            __syncwarp();
        }
        for(U prefix=lane;prefix<(1u<<root);prefix+=32){
            U bits=__brev(prefix),value=0;
            #pragma unroll
            for(U width=1;width<=root;++width){
                U match=(bits>>(32-width))-first[width];
                if(match<count[width]){value=(symbols[base[width]+match]<<4)|width;break;}
            }
            lookup[prefix]=value;
        }
        __syncwarp();
        return true;
    }
    __device__ __forceinline__ U get(U bits) const {
        U entry=lookup[low(bits,root)];
        if(entry)return entry;
        U reversed=__brev(bits);
        #pragma unroll
        for(U width=root+1;width<=15;++width){
            U match=(reversed>>(32-width))-first[width];
            if(match<count[width])return (symbols[base[width]+match]<<4)|width;
        }
        return 0;
    }
};
struct Tables {
    U lens[320];
    Tree<9,288> lit;
    Tree<7,32> dist;
    __device__ bool prepare(Stream stream,U kind,U& bit){
        const U lane=threadIdx.x;
        U nl=288,nd=32;
        if(kind==1){
            for(U i=lane;i<288;i+=32)lens[i]=i<144?8:i<256?9:i<280?7:8;
            lens[288+lane]=5;
            __syncwarp();
        }else{
            if(stream.limit()-bit<14)return false;
            U header=stream.peek(bit);bit+=14;
            nl=257+low(header,5);nd=1+low(header>>5,5);
            U nc=4+low(header>>10,4);
            if(nl>286||nd>30||stream.limit()-bit<3*nc)return false;
            // The RFC 1951 code-length permutation, not symbol order.
            constexpr Byte perm[19]={16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
            if(lane<19)lens[perm[lane]]=lane<nc?low(stream.peek(bit+3*lane),3):0;
            bit+=3*nc;__syncwarp();
            if(!dist.build(lens,19,true))return false;
            U at=0,previous=0;
            while(at<nl+nd){
                U bits=stream.peek(bit),v=dist.lookup[bits&127],width=v&15;
                if(!width)return false;
                U symbol=v>>4,repeats=1;
                bits>>=width;
                if(symbol<16)previous=symbol;
                else {
                    if(symbol==16&&!at)return false;
                    U extra=symbol==16?2:symbol==17?3:7;
                    repeats=(symbol==18?11:3)+low(bits,extra);
                    if(symbol!=16)previous=0;
                    width+=extra;
                }
                if(stream.limit()-bit<width||repeats>nl+nd-at)return false;
                bit+=width;
                for(U i=lane;i<repeats;i+=32)lens[at+i]=previous;
                at+=repeats;
            }
            __syncwarp();
            if(!lens[256])return false;
        }
        return lit.build(lens,nl)&&dist.build(lens+nl,nd,false,true);
    }
};
struct Direct {
    Byte* out;
    U* tokens;
    U window;
    __device__ U submit(U pos,U begin,U length,U code,U dist,U token){
        U lane=threadIdx.x;
        if(__any_sync(all,length&&(dist>begin||dist>window)))return distance;
        U matches=__ballot_sync(all,length&&dist);
        if(length){
            if(tokens)tokens[begin]=token;
            if(!dist)out[begin]=Byte(code);
        }
        __syncwarp();
        while(matches){
            U src=__ffs(matches)-1;
            U p=from(begin,src),d=from(dist,src),n=from(length,src);
            for(U j=lane;j<n;j+=32)out[p+j]=out[p-d+(j<d?j:j%d)];
            matches&=matches-1;
            __syncwarp();
        }
        return ok;
    }
};
// Evaluate one candidate token per input bit. The five pointer doublings
// retain only the chain reachable from lane zero. Speculation never reads
// output or modifies state. Sequential dependence remains between windows.
template<class Sink>
__device__ U decode(Tables& t,Stream s,U& bit,U size,U& pos,U& count,U& budget,Sink& sink){
    U lane=threadIdx.x;
    while(budget){
        --budget;
        U at=(bit>>3)&~3u;
        U word=lane<4?s.word(at+4*lane):0;
        U shift=(bit&31)+lane,wi=shift>>5;
        U lo=from(word,wi),mid=from(word,wi+1),hi=from(word,wi+2);
        U bits=__funnelshift_r(lo,mid,shift);
        U tail=__funnelshift_r(mid,hi,shift);
        U entry=t.lit.get(bits),code=entry>>4,span=entry&15;
        U length=code<256?1:0,dist=0,token=0;
        bool bad=!span||code>285;
        if(code>=257&&code<=285){
            U extra=code<265||code==285?0:(code-261)>>2;
            length=code<265?code-254:code==285?258:
                   3+((4+((code-265)&3))<<extra)+low(bits>>span,extra);
            span+=extra;
            U rest=__funnelshift_r(bits,tail,span);
            U next=t.dist.get(rest),key=next>>4,k=next&15;
            U dBits=key<4?0:(key>>1)-1;
            dist=key<4?key+1:1+((2+(key&1))<<dBits)+low(rest>>k,dBits);
            bad=!k||key>29;
            span+=k+dBits;
            // Some decoders accept the extra, redundant 284+31 spelling.
            // Preserve it separately so a replay never rewrites it as 285.
            token=((length-2)<<16)|dist|(code==284&&length==258?0x80000000u:0);
        }
        U next=(bad||code==256)?32:lane+span,selected=1u<<lane;
        #pragma unroll
        for(int j=0;j<5;++j){
            U link=from(next,next&31),mask=from(selected,next&31);
            if(next<32){selected|=mask;next=link;}
        }
        selected=from(selected,0);
        U last=31-__clz(selected);
        bool live=(selected>>lane)&1u;
        if(__any_sync(all,live&&bad))return huffmanTree;
        U advance=last+from(span,last);
        if(advance>s.limit()-bit)return truncated;
        bit+=advance;
        if(!live)length=0;
        U scan=inclusive(length),begin=pos+scan-length;
        U total=from(scan,31);
        if(total>size-pos)return sizeMismatch;
        U fail=sink.submit(pos,begin,length,code,dist,token);
        if(fail)return fail;
        bool done=from(code,last)==256;
        count+=__popc(selected)-U(done);pos+=total;
        if(done)return ok;
    }
    return again;
}
__device__ U adler(const Byte* out,U size){
    // Sum (1 + byte prefix) for all prefixes in parallel. Split the sum
    // over lanes before modular reduction to keep products in 64 bits.
    D a=0,b=0;
    for(U j=threadIdx.x;j<size;j+=32){
        U v=out[j];
        a+=v;b+=D(size-j)*v;
    }
    U x=U(a%65521),y=U(b%65521);
    #pragma unroll
    for(U n=16;n;n>>=1){
        x+=__shfl_xor_sync(all,x,n);
        y+=__shfl_xor_sync(all,y,n);
    }
    return ((size+y)%65521)<<16 | ((1+x)%65521);
}
__device__ __forceinline__ void sumPart(const Byte* data,U bytes,U part,U* sums){
    D a=0,b=0;
    for(U j=part*blockDim.x+threadIdx.x;j<bytes;j+=64*blockDim.x){
        U v=data[j];
        a+=v;b+=D(bytes-j)*v;
    }
    U x=U(a%65521),y=U(b%65521);
    #pragma unroll
    for(U n=16;n;n>>=1){
        x+=__shfl_down_sync(all,x,n);
        y+=__shfl_down_sync(all,y,n);
    }
    if(!(threadIdx.x&31)){atomicAdd(sums,x);atomicAdd(sums+1,y);}
}
__device__ __forceinline__ U sumValue(const U* sums,U n){
    return ((1+sums[0])%65521)|(((n+sums[1])%65521)<<16);
}
__device__ Status inflate(const Byte* input,Job job,Byte* filtered,U* tokens,Block* index,Status old,Tables& t){
    U lane=threadIdx.x;
    if(job.bytes<8||job.bytes>(1u<<29)||!job.size||job.size>0x40008000u||
       job.input>all-job.bytes||job.output>all-job.size||job.index>all-job.capacity)
        return {bounds,0,0,0};
    const Byte* z=input+job.input;
    if((z[0]&15)!=8||z[0]>120||(z[1]&32)||((z[0]*256u+z[1])%31))return {zlibHeader,0,0,0};
    Stream s{z+2,job.bytes-6};
    Byte* out=filtered+job.output;
    if(tokens)tokens+=job.output;
    if(index)index+=job.index;
    U pos=0,bit=0,blocks=0,count=0,budget=65536;
    // MPR1 retains every original block. A pixel-only reader needs just
    // one checkpoint, even for a stream flushed after every scanline.
    const bool retain=tokens!=nullptr;
    bool resume=old.code==again;
    if(resume){
        U entries=old.count&0x7fffffffu;
        if(!index||!entries||!job.capacity||(retain&&entries>job.capacity))return {restartRequired,0,0,0};
        count=old.tokens;
        if(old.count&0x80000000u){
            blocks=entries;pos=index[retain?blocks-1:0].limit;bit=old.bits;resume=false;
        }else{
            blocks=entries-1;bit=index[retain?blocks:0].begin;
        }
        __syncwarp();
    }
    for(;;){
        U slot=retain?blocks:0;
        if(index&&slot>=job.capacity)return {indexFull,blocks,count,bit};
        if(bit>s.limit()||s.limit()-bit<3)return {truncated,blocks,count,bit};
        U header=s.peek(bit),kind=low(header>>1,2);
        bool last=header&1;
        Block rec{bit,0,0,pos,0};
        bit+=3;
        if(kind==3)return {blockHeader,blocks,count,bit};
        if(!kind){
            bit=(bit+7)&~7u;
            if(s.limit()-bit<32)return {truncated,blocks,count,bit};
            U lengths=s.word(bit>>3),n=lengths&65535u;
            if((lengths>>16)!=(65535u^n))return {blockHeader,blocks,count,bit};
            bit+=32;rec.body=bit;
            if(s.limit()-bit<8*n||n>job.size-pos)return {sizeMismatch,blocks,count,bit};
            for(U j=lane;j<n;j+=32){
                out[pos+j]=s.in[bit/8+j];
                if(tokens)tokens[pos+j]=0;
            }
            bit+=8*n;pos+=n;count+=n;
            U charge=1+n/8;
            budget=budget>charge?budget-charge:0;
            __syncwarp();
        }else{
            if(!t.prepare(s,kind,bit))return {huffmanTree,blocks,count,bit};
            rec.body=bit;
            if(resume){
                Block saved=index[slot];
                if(saved.body!=bit||saved.end<bit||saved.end>s.limit()||
                   saved.limit>job.size||saved.source>saved.limit)return {restartRequired,blocks,count,bit};
                rec.source=saved.source;pos=saved.limit;bit=saved.end;
                resume=false;
                __syncwarp();
            }
            Direct sink{out,tokens,256u<<(z[0]>>4)};
            U error=decode(t,s,bit,job.size,pos,count,budget,sink);
            if(error==again){
                if(!index)return {restartRequired,blocks,count,bit};
                rec.end=bit;rec.limit=pos;
                if(!lane)index[slot]=rec;
                return {again,blocks+1,count,bit};
            }
            if(error!=ok)return {error,blocks,count,bit};
        }
        rec.end=bit;rec.limit=pos;
        if(!lane&&index&&(retain||(!last&&budget<=1)))index[slot]=rec;
        ++blocks;
        if(last)break;
        if(budget<=1){
            if(!index)return {restartRequired,blocks,count,bit};
            return {again,blocks|0x80000000u,count,bit};
        }
        --budget;
    }
    if(pos!=job.size||((bit+7)>>3)!=s.n)return {sizeMismatch,blocks,count,bit};
    const Byte* end=z+job.bytes-4;
    U expected=(U(end[0])<<24)|(U(end[1])<<16)|(U(end[2])<<8)|end[3];
    return {adler(out,pos)==expected?ok:adlerMismatch,blocks,count,bit};
}
}

// Grid = stream count, block = 32. Zero the status array once per batch.
// Relaunch while any status.code == UINT_MAX. Completed jobs are skipped.
// Each offset/size and disjoint output range must be checked by the host.
extern "C" __global__ void mica_png_inflate(const unsigned char* idat,
            const mica_png::Job* jobs,unsigned char* filtered,unsigned* tokens,
            mica_png::Block* blocks,mica_png::Status* status,unsigned count){
    using namespace mica_png;
    U i=blockIdx.x;
    if(i>=count||blockDim.x!=32)return;
    Status old=status[i];
    if(old.code!=again&&(old.bits||old.code))return;
    __shared__ Tables table;
    Status result=inflate(idat,jobs[i],filtered,tokens,blocks,old,table);
    if(!threadIdx.x)status[i]=result;
}

// Grid = 64*count, block = 256. Each lane reduces before summation.
// 16384 * 65520 + 0x40008000 stays within a 32-bit unsigned word.
extern "C" __global__ void mica_png_sums(const mica_png::Job* jobs,const unsigned char* filtered,
        const unsigned char* stream,const mica_png::Status* status,unsigned required,
        unsigned* sums,unsigned count){
    using namespace mica_png;
    U id=blockIdx.x/64,part=blockIdx.x&63;
    if(id>=count||status[id].code!=required)return;
    Job j=jobs[id];
    if(part*blockDim.x<j.size)sumPart(filtered+j.output,j.size,part,sums+4*id);
    if(stream&&part*blockDim.x<j.bytes)sumPart(stream+j.input,j.bytes,part,sums+4*id+2);
}
