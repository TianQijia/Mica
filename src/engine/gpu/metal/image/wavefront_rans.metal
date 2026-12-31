// Per-region predictive rANS. Both backends use the same packed states.
namespace gsc_pred {
inline bool emit(device B* out,thread U& available,thread U& state,bool need,U lane) {
    U mask=ballot(need);
    U bytes=popcount(mask)*2;
    if (bytes+flush::reserve>available) return false;
    available-=bytes;
    if (need) {
        put16(out+available+rank(mask,lane)*2,state);
        state>>=16;
    }
    return true;
}

}

namespace gsc_pred {
// Load channel distributions in parallel before updating the shared rANS state.
struct Event {
    U freq,lo,bits,tail,limit,inverse;
    template<bool green>
    inline void prepare(U entry,device const U* model) {
        const bool active=entry!=skip;
        const U symbol=active?(green?entry&511:entry&255):0;
        const U tok=green?greenToken(symbol):token(symbol);
        bits=green?greenBits(tok):suffix(tok);
        const U context=entry>>(green?9:8);
        const U idx=context*alphabet+tok;
        const U pdf=active?model[idx]:(scale<<16);
        inverse=active?model[idx+models*alphabet]:all/scale;
        freq=pdf>>16;lo=pdf&65535;
        limit=freq<<(32-precision-bits);
        tail=symbol&((1u<<bits)-1);
    }
    inline bool push(device B* out,thread U& at,thread U& state,U lane) const {
        bool ok=emit(out,at,state,limit && state>=limit,lane);
        state=(state<<bits)|tail;
        // floor((2^32 - 1) / freq) can underestimate the quotient by
        // at most one. Correct that case in the final rANS state.
        U q=U((ulong(state)*inverse)>>32);
        U r=state-q*freq;
        state=q*scale+r+lo+(r>=freq?scale-freq:0);
        return ok;
    }
};

// A tag and compact states precede the interleaved 16-bit words. Store
// an uncompressed rectangle if coding it would take more space.
struct gsc_pred_encodeArgs {
    device const B* src;
    alignas(8) U W;
    alignas(8) U Ht;
    alignas(8) U channels;
    device const Record* records;
    device const U* model;
    device B* slots;
    device U* sizes;
    alignas(8) U width;
};
GSC_KERNEL(gsc_pred_encode) {
    auto [src, W, Ht, channels, records, model, slots, sizes, width] = args;
    const U lane=tid;
    Tile tile(gid,W,Ht,width);
    U bytes=tile.w*tile.h*channels,at=bytes;
    device B* out=slots+(gid+1)*pitch(width)-bytes;
    U state=lower;
    flush::Encoder stateHeader(bytes);
    bool keep=bytes>flush::reserve;
    for (U t=tile.steps();t-- && keep;) {
        stateHeader.enter(out,at,state,t,tile.w,lane);
        const U first=tile.activeStart(t),end=tile.activeEnd(t);
        const bool live=lane>=first && lane<end;
        const U i=(tile.y+lane)*W+tile.x+t-2*lane;
        const Record items=live?records[i]:~Record(0);
        Event g,r,b,a;
        g.prepare<true>(H(items),model);
        r.prepare<false>(H(items>>16),model);
        b.prepare<false>(H(items>>32),model);
        if(channels==4) {
            a.prepare<false>(H(items>>48),model);
            keep&=a.push(out,at,state,lane);
        }
        keep&=b.push(out,at,state,lane);
        keep&=r.push(out,at,state,lane);
        keep&=g.push(out,at,state,lane);
    }
    if (keep) {
        stateHeader.finish(out,at,state,tile.h);
        if (!lane) sizes[gid]=bytes-at;
    } else {
        syncLanes();
        if (!lane) { out[-1]=0; sizes[gid]=bytes+1; }
        for (U i=lane;i<tile.w*tile.h;i+=32) {
            U ofs=((tile.y+i/tile.w)*W+tile.x+i%tile.w)*channels;
            storePixel(out+i*channels,channels,loadPixel(src+ofs,channels));
        }
    }
}

struct gsc_pred_compactArgs {
    device const B* slots;
    device U* frame;
};
GSC_KERNEL(gsc_pred_compact) {
    auto [slots, frame] = args;
    device const U* offsets=frame+gsc_layout::headerBytes/4+frame[8]/4;
    device B* payload=reinterpret_cast<device B*>(frame+gsc_layout::headerBytes/4+frame[8]/4+frame[7]+1);
    if (gid>=frame[7]) return;
    U i=gid, a=offsets[i], n=offsets[i+1]-a;
    U start=frame[1]==gsc_layout::indexed ? i*(fitWidth*height+4) :
            (i+1)*pitch(frame[1]==gsc_layout::regression?fitWidth:medWidth)-n;
    for (U j=tid;j<n;j+=groupSize) payload[a+j]=slots[start+j];
}

inline void fail(device U* error) {
    setBits(error,8u);
}
template<class Trace, uint channels>
inline void decodeRegion(U tid, U gid, U groupCount, device const B* payload,U length,device const U* offsets,
                                             U W,U Ht,device const U* lookup,
                                             device B* dst,device U* error,threadgroup const short* coeff) {
    const U lane=tid;
    if (simd_shuffle(lane?0u:addWord(error,0u),0)) return;
    const Tile tile(gid,W,Ht,coeff?fitWidth:medWidth);
    const U id=gid,a=offsets[id],b=offsets[id+1];
    const U raw=tile.w*tile.h*channels;
    if (b<=a || b>length || (!id && a) || (id+1==groupCount && b!=length)) {fail(error);return;}
    device const B* in=payload+a;
    const U size=b-a;
    if (!in[0]) {
        if (size!=raw+1) {fail(error);return;}
        for (U j=lane;j<tile.w*tile.h;j+=32) {
            const U ofs=((tile.y+j/tile.w)*W+tile.x+j%tile.w)*channels;
            storePixel(dst+ofs,channels,loadPixel(in+1+j*channels,channels));
        }
        return;
    }
    U state,at;
    flush::Decoder stateHeader;
    if (size>raw || !stateHeader.begin(in,size,tile.h,state,at)) {fail(error);return;}

    Trace history;
    for (U t=0;t<tile.steps();++t) {
        const U x=t-2*lane;
        const bool live=x<tile.w && lane<tile.h;
        const auto nb=history.neighbors(x,lane,tile.w);
        U pixel=0,errors=0,cross=0,copy=0;
        bool literal=true,copied=false;
        int previous=0;
        #pragma unroll
        for (U k=0;k<channels;++k) {
            const Prediction pr=nb.predict(k,pixel,cross,coeff,x&&lane,previous);
            const U context=k?pr.context+chromaOffset:greenContext(nb.base(),pr);
            const bool active=live && literal;
            const U r=state&(scale-1);
            const U range=pick(lookup,context,r);
            const U pdf=metal::select(scale<<17,range,active);
            const U tok=pdf&31, bits=k?suffix(tok):greenBits(tok);
            state=(pdf>>17)*(state>>precision)+r-((pdf>>5)&4095);
            const U tail=state&((1u<<bits)-1);
            U z;
            if (!k) {
                copied=tok<4;
                literal=tok>=4 && tok<17;
                copy=reference(nb.base(),tok);
                z=bits?(1u<<bits)+tail:tok>=4?tok-4:0;
            } else {
                z=tok<8?tok:((2u+(tok&1))<<bits)+tail;
            }
            state>>=bits;
            if (!stateHeader.refill(in,size,at,state,active,lane)) {fail(error);return;}
            const int sample=pr.reverse?255-unfold(z,255-pr.p):unfold(z,pr.p);
            const int v=copied?channel(copy,k):literal?sample:pr.p;
            previous=v-pr.p;
            const U mag=abs(v-pr.p);
            pixel|=U(v)<<(8*k);
            errors|=mag<<(8*k);
            if (k<2) cross+=mag*(k+1);
        }
        if (!stateHeader.leave(t,tile.w,at,state,lane)) {fail(error);return;}
        if (live) storePixel(dst+((tile.y+lane)*W+tile.x+x)*channels,channels,pixel);
        history.push(live?pixel:0,live?errors:0);
    }
    if (simd_any(state!=lower) || at!=size || stateHeader.pending) fail(error);
}

struct gsc_pred_decodeArgs {
    device const B* payload;
    alignas(8) U length;
    device const U* offsets;
    alignas(8) U W;
    alignas(8) U Ht;
    alignas(8) U channels;
    device const U* lookup;
    device B* dst;
    device U* error;
};
GSC_KERNEL(gsc_pred_decode) {
    auto [payload, length, offsets, W, Ht, channels, lookup, dst, error] = args;
    if (channels==3) decodeRegion<History,3>(tid,gid,groupCount,payload,length,offsets,W,Ht,lookup,dst,error,nullptr);
    else decodeRegion<History,4>(tid,gid,groupCount,payload,length,offsets,W,Ht,lookup,dst,error,nullptr);
}
} // namespace gsc_pred
