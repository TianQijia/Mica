// Standard PNG zlib streams. The wire format here is RFC 1950 / RFC 1951.
// All metadata arrays live on the device. Each input is the concatenation
// of its IDAT payloads, without the PNG chunk headers or CRC fields.
namespace mica_png {
using Byte=uchar;
using U=uint;
using D=ulong;
constant constexpr U all=0xffffffffu;
enum Error : U {
    ok, bounds, zlibHeader, blockHeader, huffmanTree, truncated, distance,
    sizeMismatch, adlerMismatch, indexFull, restartRequired, pngFilter,
    again=all
};
struct Stream {
    device const Byte* in;
    U n;
    inline U word(U at) const {
        U v=0;
        if(at+4<=n)
            return as_type<uint>(*reinterpret_cast<device const packed_uchar4*>(in+at));
        #pragma unroll
        for(U i=0;i<4;++i)if(at+i<n)v|=U(in[at+i])<<(8*i);
        return v;
    }
    // At least 24 consecutive bits if present. Missing suffix bits read
    // as zero only for table lookup. Each consumption has a bounds check.
    inline U peek(U bit) const {return word(bit>>3)>>(bit&7);}
    inline U limit() const {return n*8;}
};
inline U low(U v,U n){return v&((1u<<n)-1);}
inline U from(U v,U lane){return simd_shuffle(v,lane);}
inline U inclusive(U v){return metal::simd_prefix_inclusive_sum(v);}
template<int root,int n> struct Tree {
    U count[16],first[16],base[16],symbols[n],lookup[1u<<root];
    // Store canonical symbol numbers in increasing length and source order.
    // An empty distance alphabet is allowed only for a literal-only block.
    inline bool build(threadgroup const U* lens,U size,bool alphabet=false,bool empty=false) threadgroup {
        U lane=laneId();
        if(lane<16)count[lane]=0;
        metal::simdgroup_barrier(mem_flags::mem_threadgroup);
        for(U i=lane;i<size;i+=32){
            U k=lens[i];
            if(k)addWord(&count[k],1u);
        }
        metal::simdgroup_barrier(mem_flags::mem_threadgroup);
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
        metal::simdgroup_barrier(mem_flags::mem_threadgroup);
        // One rank calculation per symbol. Groups of 32 advance together.
        // Use lookup[0..15] as cursors until the decode table is built.
        if(lane<16)lookup[lane]=0;
        metal::simdgroup_barrier(mem_flags::mem_threadgroup);
        for(U i=0;i<size;i+=32){
            U len=i+lane<size?lens[i+lane]:0;
            U group=peersOf<4>(len);
            U rank=popcount(group&((1u<<lane)-1));
            U leader=firstSet(group)-1;
            U offset=0;
            if(len&&!rank){offset=lookup[len];lookup[len]=offset+popcount(group);}
            offset=from(offset,leader);
            if(len)symbols[base[len]+offset+rank]=i+lane;
            metal::simdgroup_barrier(mem_flags::mem_threadgroup);
        }
        for(U prefix=lane;prefix<(1u<<root);prefix+=32){
            U bits=reverse_bits(prefix),value=0;
            #pragma unroll
            for(U width=1;width<=root;++width){
                U match=(bits>>(32-width))-first[width];
                if(match<count[width]){value=(symbols[base[width]+match]<<4)|width;break;}
            }
            lookup[prefix]=value;
        }
        metal::simdgroup_barrier(mem_flags::mem_threadgroup);
        return true;
    }
    inline U get(U bits) const threadgroup {
        U entry=lookup[low(bits,root)];
        if(entry)return entry;
        U reversed=reverse_bits(bits);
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
    inline bool prepare(Stream stream,U kind,thread U& bit) threadgroup {
        const U lane=laneId();
        U nl=288,nd=32;
        if(kind==1){
            for(U i=lane;i<288;i+=32)lens[i]=i<144?8:i<256?9:i<280?7:8;
            lens[288+lane]=5;
            metal::simdgroup_barrier(mem_flags::mem_threadgroup);
        }else{
            if(stream.limit()-bit<14)return false;
            U header=stream.peek(bit);bit+=14;
            nl=257+low(header,5);nd=1+low(header>>5,5);
            U nc=4+low(header>>10,4);
            if(nl>286||nd>30||stream.limit()-bit<3*nc)return false;
            // The RFC 1951 code-length permutation, not symbol order.
            constexpr Byte perm[19]={16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
            if(lane<19)lens[perm[lane]]=lane<nc?low(stream.peek(bit+3*lane),3):0;
            bit+=3*nc;metal::simdgroup_barrier(mem_flags::mem_threadgroup);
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
            metal::simdgroup_barrier(mem_flags::mem_threadgroup);
            if(!lens[256])return false;
        }
        return lit.build(lens,nl)&&dist.build(lens+nl,nd,false,true);
    }
};
struct Direct {
    device Byte* out;
    device U* tokens;
    U window;
    inline U submit(U pos,U begin,U length,U code,U dist,U token){
        U lane=laneId();
        if(simd_any(length&&(dist>begin||dist>window)))return distance;
        U matches=ballot(length&&dist);
        if(length){
            if(tokens)tokens[begin]=token;
            if(!dist)out[begin]=Byte(code);
        }
        syncLanes();
        while(matches){
            U src=firstSet(matches)-1;
            U p=from(begin,src),d=from(dist,src),n=from(length,src);
            for(U j=lane;j<n;j+=32)out[p+j]=out[p-d+(j<d?j:j%d)];
            matches&=matches-1;
            syncLanes();
        }
        return ok;
    }
};
// Evaluate one candidate token per input bit. The five pointer doublings
// retain only the chain reachable from lane zero. Speculation never reads
// output or modifies state. Sequential dependence remains between windows.
template<class Sink>
inline U decode(threadgroup Tables& t,Stream s,thread U& bit,U size,thread U& pos,thread U& count,thread U& budget,thread Sink& sink){
    U lane=laneId();
    while(budget){
        --budget;
        U at=(bit>>3)&~3u;
        U word=lane<4?s.word(at+4*lane):0;
        U shift=(bit&31)+lane,wi=shift>>5;
        U lo=from(word,wi),mid=from(word,wi+1),hi=from(word,wi+2);
        U bits=funnel(lo,mid,shift);
        U tail=funnel(mid,hi,shift);
        U entry=t.lit.get(bits),code=entry>>4,span=entry&15;
        U length=code<256?1:0,dist=0,token=0;
        bool bad=!span||code>285;
        if(code>=257&&code<=285){
            U extra=code<265||code==285?0:(code-261)>>2;
            length=code<265?code-254:code==285?258:
                   3+((4+((code-265)&3))<<extra)+low(bits>>span,extra);
            span+=extra;
            U rest=funnel(bits,tail,span);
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
        U last=31-clz(selected);
        bool live=(selected>>lane)&1u;
        if(simd_any(live&&bad))return huffmanTree;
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
        count+=popcount(selected)-U(done);pos+=total;
        if(done)return ok;
    }
    return again;
}
inline U adler(device const Byte* out,U size){
    // Sum (1 + byte prefix) for all prefixes in parallel. Split the sum
    // over lanes before modular reduction to keep products in 64 bits.
    D a=0,b=0;
    for(U j=laneId();j<size;j+=32){
        U v=out[j];
        a+=v;b+=D(size-j)*v;
    }
    U x=U(a%65521),y=U(b%65521);
    #pragma unroll
    for(U n=16;n;n>>=1){
        x+=simd_shuffle_xor(x,n);
        y+=simd_shuffle_xor(y,n);
    }
    return ((size+y)%65521)<<16 | ((1+x)%65521);
}
inline void sumPart(device const Byte* data,U bytes,U part,device U* sums,U tid,U groupSize){
    D a=0,b=0;
    for(U j=part*groupSize+tid;j<bytes;j+=64*groupSize){
        U v=data[j];
        a+=v;b+=D(bytes-j)*v;
    }
    U x=U(a%65521),y=U(b%65521);
    #pragma unroll
    for(U n=16;n;n>>=1){
        x+=simd_shuffle_down(x,n);
        y+=simd_shuffle_down(y,n);
    }
    if(!(tid&31)){addWord(sums,x);addWord(sums+1,y);}
}
inline U sumValue(device const U* sums,U n){
    return ((1+sums[0])%65521)|(((n+sums[1])%65521)<<16);
}
inline Status inflate(device const Byte* input,Job job,device Byte* filtered,device U* tokens,device Block* index,Status old,threadgroup Tables& t){
    U lane=laneId();
    if(job.bytes<8||job.bytes>(1u<<29)||!job.size||job.size>0x40008000u||
       job.input>all-job.bytes||job.output>all-job.size||job.index>all-job.capacity)
        return {bounds,0,0,0};
    device const Byte* z=input+job.input;
    if((z[0]&15)!=8||z[0]>120||(z[1]&32)||((z[0]*256u+z[1])%31))return {zlibHeader,0,0,0};
    Stream s{z+2,job.bytes-6};
    device Byte* out=filtered+job.output;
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
        syncLanes();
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
            syncLanes();
        }else{
            if(!t.prepare(s,kind,bit))return {huffmanTree,blocks,count,bit};
            rec.body=bit;
            if(resume){
                Block saved=index[slot];
                if(saved.body!=bit||saved.end<bit||saved.end>s.limit()||
                   saved.limit>job.size||saved.source>saved.limit)return {restartRequired,blocks,count,bit};
                rec.source=saved.source;pos=saved.limit;bit=saved.end;
                resume=false;
                syncLanes();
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
    device const Byte* end=z+job.bytes-4;
    U expected=(U(end[0])<<24)|(U(end[1])<<16)|(U(end[2])<<8)|end[3];
    return {adler(out,pos)==expected?ok:adlerMismatch,blocks,count,bit};
}
}

// Grid = stream count, block = 32. Zero the status array once per batch.
// Relaunch while any status.code == UINT_MAX. Completed jobs are skipped.
// Each offset/size and disjoint output range must be checked by the host.
struct mica_png_inflateArgs {
    device const uchar* idat;
    device const mica_png::Job* jobs;
    device uchar* filtered;
    device uint* tokens;
    device mica_png::Block* blocks;
    device mica_png::Status* status;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_inflate) {
    auto [idat, jobs, filtered, tokens, blocks, status, count] = args;
    using namespace mica_png;
    U i=gid;
    if(i>=count||groupSize!=32)return;
    Status old=status[i];
    if(old.code!=again&&(old.bits||old.code))return;
    threadgroup Tables table;
    Status result=inflate(idat,jobs[i],filtered,tokens,blocks,old,table);
    if(!tid)status[i]=result;
}

// Grid = 64*count, block = 256. Each lane reduces before summation.
// 16384 * 65520 + 0x40008000 stays within a 32-bit uint word.
struct mica_png_sumsArgs {
    device const mica_png::Job* jobs;
    device const uchar* filtered;
    device const uchar* stream;
    device const mica_png::Status* status;
    alignas(8) uint required;
    device uint* sums;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_sums) {
    auto [jobs, filtered, stream, status, required, sums, count] = args;
    using namespace mica_png;
    U id=gid/64,part=gid&63;
    if(id>=count||status[id].code!=required)return;
    Job j=jobs[id];
    if(part*groupSize<j.size)sumPart(filtered+j.output,j.size,part,sums+4*id,tid,groupSize);
    if(stream&&part*groupSize<j.bytes)sumPart(stream+j.input,j.bytes,part,sums+4*id+2,tid,groupSize);
}
