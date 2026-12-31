#pragma once
// Per-region predictive rANS. Both backends use the same packed states.
namespace gsc_pred {
GSC_FN bool emit(GSC_GLOBAL B* out,GSC_THREAD U& available,GSC_THREAD U& state,bool need,U lane) {
    U mask=gsc_math::votes(need);
    U bytes=gsc_math::population(mask)*2;
    if (bytes+flush::reserve>available) return false;
    available-=bytes;
    if (need) {
        put16(out+available+rank(mask,lane)*2,state);
        state>>=16;
    }
    return true;
}

// Load channel distributions in parallel before updating the shared rANS state.
struct Event {
    U freq,lo,bits,tail,limit,inverse;
    template<bool green>
    GSC_FN void prepare(U entry,GSC_GLOBAL const U* model) {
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
    GSC_FN bool push(GSC_GLOBAL B* out,GSC_THREAD U& at,GSC_THREAD U& state,U lane) const {
        bool ok=emit(out,at,state,limit && state>=limit,lane);
        state=(state<<bits)|tail;
        // floor((2^32 - 1) / freq) can underestimate the quotient by
        // at most one. Correct that case in the final rANS state.
        U q=gsc_math::highProduct(state,inverse);
        U r=state-q*freq;
        state=q*scale+r+lo+(r>=freq?scale-freq:0);
        return ok;
    }
};

// A tag and compact states precede the interleaved 16-bit words. Store
// an uncompressed rectangle if coding it would take more space.
GSC_FN void encodeRegion(U lane, U gid, GSC_GLOBAL const B* src, U W, U Ht, U channels,
                         GSC_GLOBAL const Record* records, GSC_GLOBAL const U* model,
                         GSC_GLOBAL B* slots, GSC_GLOBAL U* sizes, U width) {
    Tile tile(gid,W,Ht,width);
    U bytes=tile.w*tile.h*channels,at=bytes;
    GSC_GLOBAL B* out=slots+(gid+1)*pitch(width)-bytes;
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
        gsc_math::sync();
        if (!lane) { out[-1]=0; sizes[gid]=bytes+1; }
        for (U i=lane;i<tile.w*tile.h;i+=32) {
            U ofs=((tile.y+i/tile.w)*W+tile.x+i%tile.w)*channels;
            storePixel(out+i*channels,channels,loadPixel(src+ofs,channels));
        }
    }
}

template<class Trace, unsigned channels>
GSC_FN void decodeRegion(U lane, U gid, U groupCount, GSC_GLOBAL const B* payload,
                         U length, GSC_GLOBAL const U* offsets, U W, U Ht,
                         GSC_GLOBAL const U* lookup, GSC_GLOBAL B* dst,
                         GSC_GLOBAL U* error, GSC_LOCAL const short* coeff) {
    if (rejected(error,lane)) return;
    const Tile tile(gid,W,Ht,coeff?fitWidth:medWidth);
    const U id=gid,a=offsets[id],b=offsets[id+1];
    const U raw=tile.w*tile.h*channels;
    if (b<=a || b>length || (!id && a) || (id+1==groupCount && b!=length)) {fail(error);return;}
    GSC_GLOBAL const B* in=payload+a;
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

    lookup=prepareLookup(lookup,lane);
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
            const U pdf=distribution(lookup,context,r,active);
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
    if (gsc_math::any(state!=lower) || at!=size || stateHeader.pending) fail(error);
}

} // namespace gsc_pred
