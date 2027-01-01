#pragma once
// MPR1 stores PNG row choices, original RFC 1951 code-tree headers, block
// boundaries and corrections to the deterministic match predictor. Integers
// are little-endian except the original four zlib trailer bytes.
namespace mica_png {
GSC_CONST U mpr=0x3152504du, prefixBytes=32, blockBytes=16;
GSC_CONST U maxReplayBlock=16u<<20, maxReplayEdits=1u<<20;
enum ReplayError : U { malformed=20, notSupported, mismatch, noSpace };
struct Profile { U matches,shorts,nonRun,other; };
// Only standard, fitted FLEVEL 2 streams can request a longer search.
// The selected depth already travels in the MPR1 model word.
GSC_FN Forecast replayModel(Profile s,U flevel,U hint){
    U kind=!s.matches?0:!s.nonRun?1:s.shorts*5>s.matches?3:6;
    U level=flevel==3?9:6;
    U depth=level==9?32u:16u;
    if(kind==6 && flevel==2 && (hint==24 || hint==32))depth=hint;
    return {kind,depth,kind<3||flevel==0?0u:level==9?259u:16u,level};
}
struct Portion { U first,previous,bytes,offset; };
GSC_CONST U partitions=8;
GSC_FN Block partOf(Block r,U i){
    U width=(r.limit-r.source+partitions-1)/partitions;
    U start=r.source+width*i;
    r.source=start<r.limit?start:r.limit;
    if(r.source+width<r.limit)r.limit=r.source+width;
    return r;
}
GSC_FN void put32(GSC_GLOBAL Byte* dst,U v){
    dst[0]=Byte(v);dst[1]=Byte(v>>8);dst[2]=Byte(v>>16);dst[3]=Byte(v>>24);
}
GSC_FN U bytesFor(U v){
    return v<128?1:v<(1u<<14)?2:v<(1u<<21)?3:v<(1u<<28)?4:5;
}
GSC_FN void putVar(GSC_GLOBAL Byte* p,U v){
    while(v>=128){*p++=Byte(v|128);v>>=7;}
    *p=Byte(v);
}
// A single difference names the actual token, not a modified bit prefix.
// The match length is normally implied by its distance: walk the common
// prefix in the recovered bytes. Only non-maximal matches need it explicitly.
template<bool write>
GSC_DEVICE Portion differences(GSC_GLOBAL const Byte* raw,U size,GSC_GLOBAL const U* tokens,GSC_GLOBAL const U* predicted,
                               U lazy,Block r,GSC_GLOBAL Byte* dest,U previous){
    U lane=gsc_math::lane(),total=0,first=all;
    for(U begin=r.source;begin<r.limit;begin+=32){
        U p=begin+lane;
        U truth=p<r.limit?tokens[p]:all;
        bool different=truth!=all&&truth!=forecast(predicted,p,size,lazy);
        U mask=gsc_math::votes(different);
        if(!mask)continue;
        if(!write&&first==all)first=begin+gsc_math::trailingZeros(mask);
        U earlier=mask&((1u<<lane)-1);
        U last=earlier?begin+32-gsc_math::leadingZeros(earlier):previous;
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
            GSC_GLOBAL Byte* ptr=dest+total+sum-bytes;
            putVar(ptr,delta);
            if(truth){
                ptr+=width;
                U value=(dist-1)|(U(explicitLength)<<15);
                ptr[0]=Byte(value);ptr[1]=Byte(value>>8);
                if(explicitLength)ptr[2]=Byte(len-3);
            }
        }
        previous=begin+32-gsc_math::leadingZeros(mask);
        total+=from(sum,31);
    }
    return {first,previous,total,0};
}

GSC_DEVICE bool getVar(GSC_GLOBAL const Byte* src,GSC_THREAD U& at,U size,GSC_THREAD U& v){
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
GSC_FN void bitsOr(GSC_GLOBAL U* dst,U bit,D value,U width){
    U i=bit>>5,shift=bit&31;
    gsc_math::setBits(dst+i,U(value)<<shift);
    if(shift+width>32)gsc_math::setBits(dst+i+1,U(value>>(32-shift)));
    if(shift+width>64)gsc_math::setBits(dst+i+2,U(value>>(64-shift)));
}
template<int root,int n>
GSC_DEVICE void encoding(GSC_LOCAL Tree<root,n>& t){
    U lane=gsc_math::lane();
    for(U i=lane;i<n;i+=32)t.lookup[i]=0;
    gsc_math::sync();
    for(U w=1;w<=15;++w){
        for(U k=lane;k<t.count[w];k+=32){
            U symbol=t.symbols[t.base[w]+k],code=gsc_math::reverse(t.first[w]+k)>>(32-w);
            t.lookup[symbol]=(code<<4)|w;
        }
    }
    gsc_math::sync();
}
// A finalized token uses bits 0..24 and 31. In a windowed decode, mark a
// correction in the same word so even a replacement literal is countable.
GSC_CONST U corrected=1u<<30;
GSC_DEVICE U corrections(GSC_GLOBAL const Byte* src,U size,GSC_GLOBAL const Byte* raw,U rawBytes,Block rec,GSC_GLOBAL U* overrides,U marker,GSC_THREAD U& count){
    // Parse variable-length correction records speculatively at every byte
    // boundary. No speculative lane may fetch a history byte or write output.
    U at=0,p=rec.source,lane=gsc_math::lane();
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
        mask=from(mask,0)&gsc_math::votes(start<size);
        bool selected=(mask>>lane)&1;
        if(gsc_math::any(selected&&(!valid||(item>>1)>=rec.limit-p)))return malformed;
        U rank=inclusive(selected?1+(item>>1):0);
        U total=from(rank,31),where=p+rank-1;
        // Each individual delta is bounded by maxReplayBlock. Even a full
        // SIMD group of them cannot overflow the 32-bit inclusive scan.
        if(total>rec.limit-p||gsc_math::any(selected&&dist>where))return malformed;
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
        if(gsc_math::any(bad))return malformed;
        if(selected)overrides[where]=token|marker;
        p+=total;
        at=from(cursor,31-gsc_math::leadingZeros(mask));
        count+=gsc_math::population(mask);
    }
    gsc_math::sync();
    return ok;
}
GSC_FN U symbolBits(GSC_LOCAL const Tables& t,U token,U literal,GSC_THREAD D& value){
    if(!token){
        U code=t.lit.lookup[literal];
        value=code>>4;return code&15;
    }
    U len=((token>>16)&32767)+2,d=token&65535;
    if(len<3||len>258||!d||d>32768)return 0;
    U below=len-3;
    bool short258=len==258&&!(token>>31);
    U eb=len<11||short258?0:31-gsc_math::leadingZeros(below)-2;
    U ls=len<11?len+254:short258?285:265+4*(eb-1)+((below>>eb)-4);
    U eDist=d<5?0:31-gsc_math::leadingZeros(d-1)-1;
    U ds=d<5?d-1:2*(eDist+1)+(((d-1)>>eDist)-2);
    U lc=t.lit.lookup[ls],dc=t.dist.lookup[ds],a=lc&15,b=dc&15;
    if(!a||!b)return 0;
    value=(lc>>4)|(D(low(below,eb))<<a)|(D(dc>>4)<<(a+eb))|
          (D(low(d-1,eDist))<<(a+eb+b));
    return a+eb+b+eDist;
}
GSC_DEVICE U replay(GSC_LOCAL Tables& t,GSC_GLOBAL const Byte* payload,U bytes,Block rec,Job j,Forecast model,U window,
                    GSC_GLOBAL const Byte* raw,GSC_GLOBAL const U* pred,GSC_GLOBAL U* overrides,GSC_GLOBAL U* dst){
    U lane=gsc_math::lane();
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
        selected=from(selected,0)&gsc_math::votes(p<rec.limit);
        U last=31-gsc_math::leadingZeros(selected),advance=last+from(len,last);
        if(advance>rec.limit-pos)return malformed;
        bool active=(selected>>lane)&1;
        D value=0;
        U width=active?symbolBits(t,token,raw[p],value):0;
        if(gsc_math::any(active&&(!width||(token&65535)>p||(token&65535)>window)))return malformed;
        used+=gsc_math::population(selected&gsc_math::votes(edited));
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
GSC_DEVICE U unpack(GSC_GLOBAL const Byte* source,Slice slice,Job j,Plane p,GSC_GLOBAL Forecast* model,
                    GSC_GLOBAL Block* blocks,GSC_GLOBAL U* offsets,GSC_GLOBAL Byte* filters,GSC_GLOBAL Byte* stream,GSC_THREAD Status& state){
    GSC_GLOBAL const Byte* bytes=source+slice.recipeOffset;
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
        GSC_GLOBAL const Byte* d=bytes+prefixBytes+p.height+k*blockBytes;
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
    GSC_GLOBAL Byte* z=stream+j.input;
    z[0]=Byte(a);z[1]=Byte(b);z[j.bytes-5]=bytes[22];
    put32(z+j.bytes-4,load32(bytes+24));
    state.count=count;state.bits=bit;
    return ok;
}
} // namespace mica_png
