// Metal histogram shards and the two-level predictive decode table.
namespace gsc_pred {
inline void count(device U* hist,U context,U tok,bool live) {
    const U key=context*alphabet+tok;
    if (live) addWord(hist+key,1u);
}

// One aligned 64-bit record per pixel in raster order. Green uses 9 value
// bits and 7 context bits. R, B and alpha use 8+8 bits. Skipped components
// never update the rANS state.
struct gsc_analyzeArgs {
    device const B* src;
    alignas(8) U W;
    alignas(8) U Ht;
    alignas(8) U channels;
    device Record* records;
    device U* hist;
};
GSC_KERNEL(gsc_analyze) {
    auto [src, W, Ht, channels, records, hist] = args;
    const U lane=tid;
    Tile tile(gid,W,Ht,medWidth);
    hist+=(gid&(gsc_metal::histogramCopies-1))*models*alphabet;
    History history;
    for (U t=0;t<tile.steps();++t) {
        U first=tile.activeStart(t),end=tile.activeEnd(t),x=t-2*lane;
        bool live=lane>=first && lane<end;
        const U pixel=live?loadPixel(src+((tile.y+lane)*W+tile.x+x)*channels,channels):0;
        const Neighbors nb=history.neighbors(x,lane,tile.w);
        U errors=0,cross=0,labels=0,deltas=0;
        #pragma unroll
        for (U k=0;k<4;++k) {
            if (k>=channels) break;
            const Prediction pr=nb.predict(k,pixel,cross);
            const int v=channel(pixel,k);
            const U z=fold(v,pr.p), mag=abs(v-pr.p);
            const U context=k?pr.context+chromaOffset:greenContext(nb.base(),pr);
            labels|=context<<(8*k);
            deltas|=z<<(8*k);
            errors|=mag<<(8*k);
            if (k<2) cross+=mag*(k+1);
        }
        const U code=greenCode(nb,pixel,errors,deltas&255);
        const U context=labels&255;
        count(hist,context,greenToken(code),live);
        Record packed=(context<<9)|code;
        #pragma unroll
        for (U k=1;k<4;++k) {
            if (k>=channels) break;
            const U z=(deltas>>(8*k))&255;
            const U c=(labels>>(8*k))&255;
            count(hist,c,token(z),live && code<copyFirst);
            packed|=Record(code<copyFirst?(c<<8)|z:skip)<<(16*k);
        }
        if (live) records[(tile.y+lane)*W+tile.x+x]=packed;
        history.push(pixel,live?errors:0);
    }
}

struct gsc_modelArgs {
    device U* hist;
    device H* model;
};
GSC_KERNEL(gsc_model) {
    auto [hist, model] = args;
    U m=gid,k=tid, id=m*alphabet+k;
    U count=0;
    if (k<alphabet) {
        #pragma unroll
        for (U shard=0; shard<gsc_metal::histogramCopies; ++shard)
            count+=hist[shard*models*alphabet+id];
    }
    normalize(m,k,count,hist,model);
}

inline bool rejected(device U* error,U lane) {
    return simd_shuffle(lane?0u:addWord(error,0u),0)!=0;
}
inline void fail(device U* error) { setBits(error,8u); }

struct gsc_lookupArgs {
    device const H* model;
    device U* lookup;
    device U* error;
};
GSC_KERNEL(gsc_lookup) {
    auto [model, lookup, error] = args;
    U m=gid,k=tid;
    if (rejected(error,k)) return;
    U count=k<alphabet ? model[m*alphabet+k] : 0;
    U sum=scan(count);
    if (simd_any(count&(minimum(m,k)-1)) || last(sum)!=scale) {
        if (!k) setBits(error,8u);
        return;
    }
    // Most 32-slot buckets map to one symbol. A boundary bucket uses
    // a short subtable addressed by the symbol containing its first slot.
    // Different symbols fill disjoint spans, with no per-slot atomics.
    constexpr U width=gsc_metal::lookupWidth, coarse=scale/width;
    const U lo=sum-count,first=(lo+width-1)/width;
    const U owners=ballot(first*width<sum);
    if (!count) return;
    const U entry=(count<<17)|(lo<<5)|k;
    for (U i=first;i<sum/width;++i) lookup[m*coarse+i]=entry;
    const U head=lo&(width-1);
    if (head) {
        // A partial head always has a previous nonempty owner.
        const U owner=31u-clz(owners&((1u<<k)-1));
        U offset=models*coarse+(m*alphabet+owner)*width;
        for (U i=head;i<min(width,head+count);++i) lookup[offset+i]=entry;
    }
    const U tail=sum&(width-1);
    if (tail && first<=sum/width) {
        U offset=models*coarse+(m*alphabet+k)*width;
        lookup[m*coarse+sum/width]=0x80000000|offset;
        for(U i=0;i<tail;++i)lookup[offset+i]=entry;
    }
}
inline U pick(device const U* lookup,U m,U r) {
    constexpr U width=gsc_metal::lookupWidth, coarse=scale/width;
    const U entry=lookup[m*coarse+r/width];
    return (entry>>31)?lookup[(entry&0x7fffffff)+(r&(width-1))]:entry;
}

// The two-level table is shared by all threadgroups.
inline device const U* prepareLookup(device const U* lookup,U) { return lookup; }
inline U distribution(device const U* lookup,U m,U r,bool active) {
    return metal::select(scale<<17,pick(lookup,m,r),active);
}

inline U read16(device const B* p) { return as_type<ushort>(*reinterpret_cast<device const packed_uchar2*>(p)); }
inline U read32(device const B* p) { return as_type<uint>(*reinterpret_cast<device const packed_uchar4*>(p)); }
inline void put16(device B* p,U x) { *reinterpret_cast<device packed_uchar2*>(p)=as_type<packed_uchar2>(ushort(x)); }
inline void put32(device B* p,U x) { *reinterpret_cast<device packed_uchar4*>(p)=as_type<packed_uchar4>(x); }
inline U rank(U votes, U lane) { return popcount(votes & ((1u<<lane)-1)); }
} // namespace gsc_pred
