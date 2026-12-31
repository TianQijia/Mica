namespace mica_png {
__device__ bool getVar(const Byte* src,U& at,U size,U& v){
    v=0;
    for(U k=0;k<=28;k+=7){
        if(at>=size)return false;
        U b=src[at++];
        if(k==28&&b>=16)return false;
        v|=(b&127)<<k;
        if(!(b&128))return k==0||b!=0;
    }
    return false;
}
__device__ __forceinline__ void bitsOr(U* dst,U bit,D value,U width){
    U i=bit>>5,shift=bit&31;
    atomicOr(dst+i,U(value)<<shift);
    if(shift+width>32)atomicOr(dst+i+1,U(value>>(32-shift)));
    if(shift+width>64)atomicOr(dst+i+2,U(value>>(64-shift)));
}
template<int root,int n>
__device__ void encoding(Tree<root,n>& t){
    U lane=threadIdx.x;
    for(U i=lane;i<n;i+=32)t.lookup[i]=0;
    __syncwarp();
    for(U w=1;w<=15;++w){
        for(U k=lane;k<t.count[w];k+=32){
            U symbol=t.symbols[t.base[w]+k],code=__brev(t.first[w]+k)>>(32-w);
            t.lookup[symbol]=(code<<4)|w;
        }
    }
    __syncwarp();
}
// A finalized token uses bits 0..24 and 31. In a windowed decode, mark a
// correction in the same word so even a replacement literal is countable.
constexpr U corrected=1u<<30;
__device__ U corrections(const Byte* src,U size,const Byte* raw,U rawBytes,Block rec,U* overrides,U marker,U& count){
    // Parse variable-length correction records speculatively at every byte
    // boundary. No speculative lane may fetch a history byte or write output.
    U at=0,p=rec.source,lane=threadIdx.x;
    while(at<size){
        U start=at+lane,cursor=start,item=0,dist=0,exact=0;
        bool valid=start<size&&getVar(src,cursor,size,item);
        if(valid&&(item&1)){
            valid=size-cursor>=2;
            if(valid){
                U value=src[cursor]|U(src[cursor+1])<<8;
                cursor+=2;
                dist=(value&32767)+1;
                if(value&32768){
                    valid=cursor<size;
                    if(valid)exact=src[cursor++]+3;
                }
            }
        }
        U mask=1u<<lane,next=valid?cursor-at:32;
        #pragma unroll
        for(U depth=0;depth<5;++depth){
            U link=from(next,next&31),other=from(mask,next&31);
            if(next<32){mask|=other;next=link;}
        }
        mask=from(mask,0)&__ballot_sync(all,start<size);
        bool selected=(mask>>lane)&1;
        if(__any_sync(all,selected&&(!valid||(item>>1)>=rec.limit-p)))return malformed;
        U rank=inclusive(selected?1+(item>>1):0);
        U total=from(rank,31),where=p+rank-1;
        // Each individual delta is bounded by maxReplayBlock. Even a full
        // warp of them cannot overflow the 32-bit inclusive scan.
        if(total>rec.limit-p||__any_sync(all,selected&&dist>where))return malformed;
        U token=0;
        bool bad=false;
        if(selected&&dist){
            U maxlen=rawBytes-where<258?rawBytes-where:258;
            U n=common(raw+where,raw+where-dist,maxlen);
            bad=exact>n;
            if(exact)n=exact;
            bad|=n<3||n>rec.limit-where;
            token=((n-2)<<16)|dist|(exact==258?0x80000000u:0);
        }
        if(__any_sync(all,bad))return malformed;
        if(selected)overrides[where]=token|marker;
        p+=total;
        at=from(cursor,31-__clz(mask));
        count+=__popc(mask);
    }
    __syncwarp();
    return ok;
}
__device__ __forceinline__ U symbolBits(const Tables& t,U token,U literal,D& value){
    if(!token){
        U code=t.lit.lookup[literal];
        value=code>>4;return code&15;
    }
    U len=((token>>16)&32767)+2,d=token&65535;
    if(len<3||len>258||!d||d>32768)return 0;
    U below=len-3;
    bool short258=len==258&&!(token>>31);
    U eb=len<11||short258?0:31-__clz(below)-2;
    U ls=len<11?len+254:short258?285:265+4*(eb-1)+((below>>eb)-4);
    U eDist=d<5?0:31-__clz(d-1)-1;
    U ds=d<5?d-1:2*(eDist+1)+(((d-1)>>eDist)-2);
    U lc=t.lit.lookup[ls],dc=t.dist.lookup[ds],a=lc&15,b=dc&15;
    if(!a||!b)return 0;
    value=(lc>>4)|(D(low(below,eb))<<a)|(D(dc>>4)<<(a+eb))|
          (D(low(d-1,eDist))<<(a+eb+b));
    return a+eb+b+eDist;
}
__device__ U replay(Tables& t,const Byte* payload,U bytes,Block rec,Job j,Forecast model,U window,
                    const Byte* raw,const U* pred,U* overrides,U* dst){
    U lane=threadIdx.x;
    U headBits=rec.body-rec.begin,headBytes=(headBits+7)>>3;
    Stream s{payload,headBytes};
    U kind=(payload[0]>>1)&3;
    U base=(j.input+2)*8;
    for(U p=lane*8;p<headBits;p+=256){
        U n=headBits-p<8?headBits-p:8;
        bitsOr(dst,base+rec.begin+p,low(payload[p/8],n),n);
    }
    if(!kind){
        U align=((rec.begin+3+7)&~7u)-rec.begin;
        if(headBits!=align+32||bytes!=headBytes||rec.end-rec.body!=(rec.limit-rec.source)*8ull)
            return malformed;
        U len=low(s.peek(align),16),inv=low(s.peek(align+16),16);
        if(len!=(65535u^inv)||len!=rec.limit-rec.source)return malformed;
        for(U p=lane;p<len;p+=32)
            bitsOr(dst,base+rec.body+p*8,raw[rec.source+p],8);
        return ok;
    }
    U offset=3;
    if(kind==3||!t.prepare(s,kind,offset)||offset!=headBits)return malformed;
    encoding(t.lit);encoding(t.dist);
    U edits=0;
    if(corrections(payload+headBytes,bytes-headBytes,raw,j.size,rec,overrides,pred?0:corrected,edits))
        return malformed;
    U bit=rec.body,pos=rec.source,used=0;
    while(pos<rec.limit){
        // Each lane proposes a token at one possible start. Keep only the
        // chain reachable from the next real uncompressed byte.
        U p=pos+lane,token=0;
        bool edited=false;
        if(p<rec.limit&&model.kind){
            if(pred){
                U actual=edits?overrides[p]:all;
                edited=actual!=all;
                token=edited?actual:forecast(pred,p,j.size,model.lazy);
            }else{
                U actual=overrides[p];
                edited=(actual&corrected)!=0;
                token=actual&~corrected;
            }
        }
        U len=token?((token>>16)&32767)+2:1;
        U selected=all;
        if(model.kind){
            selected=1u<<lane;
            U next=lane+len;
            #pragma unroll
            for(U i=0;i<5;++i){
                U link=from(next,next&31),mask=from(selected,next&31);
                if(next<32){selected|=mask;next=link;}
            }
        }
        selected=from(selected,0)&__ballot_sync(all,p<rec.limit);
        U last=31-__clz(selected),advance=last+from(len,last);
        if(advance>rec.limit-pos)return malformed;
        bool active=(selected>>lane)&1;
        D value=0;
        U width=active?symbolBits(t,token,raw[p],value):0;
        if(__any_sync(all,active&&(!width||(token&65535)>p||(token&65535)>window)))return malformed;
        used+=__popc(selected&__ballot_sync(all,edited));
        U sum=inclusive(width),total=from(sum,31);
        if(total>rec.end-bit)return mismatch;
        if(active)bitsOr(dst,base+bit+sum-width,value,width);
        bit+=total;
        pos+=advance;
    }
    U stop=t.lit.lookup[256];
    if((stop&15)!=rec.end-bit||used!=edits)return mismatch;
    if(!lane)bitsOr(dst,base+bit,stop>>4,stop&15);
    return ok;
}
__device__ U unpack(const Byte* source,Slice slice,Job j,Plane p,Forecast* model,
                    Block* blocks,U* offsets,Byte* filters,Byte* stream,Status& state){
    const Byte* bytes=source+slice.recipeOffset;
    U size=slice.recipeBytes;
    if(size<prefixBytes+p.height||load32(bytes)!=mpr||load32(bytes+4)!=j.bytes||load32(bytes+8)!=j.size)
        return malformed;
    U count=load32(bytes+12);
    Forecast f=unpackModel(load32(bytes+16));
    if(!known(f)||!count||count>j.capacity||count>(size-prefixBytes-p.height)/blockBytes)
        return malformed;
    U a=bytes[20],b=bytes[21];
    if((a&15)!=8||a>120||(b&32)||((a*256+b)%31)||bytes[23])return malformed;
    U at=prefixBytes+p.height+count*blockBytes;
    U pos=0,bit=0;
    const U bitLimit=(j.bytes-6)*8;
    for(U k=0;k<count;++k){
        const Byte* d=bytes+prefixBytes+p.height+k*blockBytes;
        U end=load32(d),limit=load32(d+4),header=load32(d+8),next=load32(d+12);
        if(end<=bit||end>bitLimit||limit<pos||limit>j.size||limit-pos>maxReplayBlock||
           header<3||header>8192||header>end-bit||next<at||next>size||
           next-at<((header+7)>>3)||next-at-((header+7)>>3)>maxReplayEdits)
            return malformed;
        if((bytes[at]&1)!=U(k+1==count))return malformed;
        if((header&7)&&(bytes[at+header/8]>>(header&7)))return malformed;
        blocks[j.index+k]={bit,bit+header,end,pos,limit};
        offsets[j.index+k]=at;
        at=next;pos=limit;bit=end;
    }
    if(at!=size||pos!=j.size||((bit+7)>>3)!=j.bytes-6)return malformed;
    U padding=(bit&7)?(255u<<(bit&7))&255u:0;
    if(bytes[22]&~padding)return malformed;
    *model=f;
    Byte* z=stream+j.input;
    z[0]=Byte(a);z[1]=Byte(b);z[j.bytes-5]=bytes[22];
    put32(z+j.bytes-4,load32(bytes+24));
    state.count=count;state.bits=bit;
    return ok;
}
}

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
