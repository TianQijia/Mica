// GSC1 mode 4: predictive palette indices.
// One 256-thread threadgroup per 512 x 32 region. Source indices are produced by
// pal_map. The palette and the 4-byte model per color are stored in frame aux.
// All device pointers except index and payload point to aligned u32 buffers.
// Expand all 8*4096 states to single-load entries. A palette region
// has one dependency chain per row, so a second dependent load is costly.
namespace gsc_pal_ans {
inline void fail(device U* error) {
    setBits(error, 4u);
}
// Each block builds one model. Shared scratch is reused between reductions.
inline U maximum(U tid, U x, threadgroup U* shared) {
    const U t = tid;
    for (U d=16; d; d>>=1) x=max(x,simd_shuffle_xor(x,d));
    if (!(t & 31)) shared[t >> 5] = x;
    syncGroup();
    U m = 0;
    #pragma unroll
    for (U i=0; i<8; ++i) m=max(m,shared[i]);
    syncGroup();
    return m;
}
inline U scan(U tid, U value, threadgroup U* shared, thread U& before) {
    const U t=tid, lane=t&31;
    U x=value;
    for (U d=1;d<32;d<<=1) {
        U v=simd_shuffle_up(x,d);
        if (lane>=d) x+=v;
    }
    if (lane==31) shared[t>>5]=x;
    syncGroup();
    before=x-value;
    U total=0;
    #pragma unroll
    for (U i=0;i<8;++i) {
        U v=shared[i];
        if (i<(t>>5)) before+=v;
        total+=v;
    }
    syncGroup();
    return total;
}
template<bool encode>
inline void makeTable(U gid, U tid, U groupSize, threadgroup U* shared, device U* work, device const U* weights, U k, device U* lookup, device U* error) {
    const U t=tid, c=gid;

    if (groupSize!=256 || c>=contexts || !k || k>256) {
        if constexpr (!encode) fail(error);
        return;
    }
    U code;
    if constexpr (encode) {
        const U n=work[model+c*bins+t];
        code=quantize(maximum(tid,n,shared),n);
        if (code) setBits(work+t,code<<(4*c));
    } else {
        code=t<k?(weights[t]>>(4*c))&15u:0u;
    }
    const U weight=code?(1u<<(code-1)):0u;
    U unused;
    const U sum=scan(tid,weight,shared,unused);
    if constexpr (!encode) {
        const U highest=maximum(tid,code,shared);
        if ((sum && highest!=15) || (!sum && !c)) fail(error);
    }
    if (!sum) {
        if constexpr (!encode) {
            for (U i=t;i<scale;i+=256) lookup[c*scale+i]=absent;
        }
        return;
    }
    const U value=(U(weight!=0)<<23)+(weight>sum/scale?weight-sum/scale:0);
    U prefix;
    const U total=scan(tid,value,shared,prefix);
    const U start=cumulative(prefix,total), freq=cumulative(prefix+value,total)-start;
    if constexpr (encode) {
        work[model+c*bins+t]=(freq<<precision)|start;
    } else {
        // The low byte still carries the index, followed by 12-bit
        // (frequency - 1) and 12-bit cumulative frequency.
        const U entry=t|((freq-1)<<8)|(start<<20);
        const U lane=t&31;
        U large=ballot(freq>32);
        if (freq<=32) for (U i=0;i<freq;++i) lookup[c*scale+start+i]=entry;
        while (large) {
            const U owner=firstSet(large)-1;
            const U pos=simd_shuffle(start,owner);
            const U n=simd_shuffle(freq,owner);
            const U item=simd_shuffle(entry,owner);
            for (U i=lane;i<n;i+=32) lookup[c*scale+pos+i]=item;
            large&=large-1;
        }
    }
}
inline U rank(U m, U lane) {
    return popcount(m & ((1u<<lane)-1));
}
inline U advance(U state, U table) {
    const U freq=table >> precision;
    U q=state/freq, r=state-q*freq;
    return (q<<precision)+r+(table&(scale-1));
}
} // namespace gsc_pal_ans

// The workspace is 2304 u32s, zero-initialized, including the first 256
// words where pal_ans_build leaves the model (only k words are serialized).
struct pal_ans_histArgs {
    device const uchar* index;
    alignas(8) uint w;
    alignas(8) uint h;
    device const uint* palette;
    device uint* work;
};
GSC_KERNEL(pal_ans_hist) {
    auto [index, w, h, palette, work] = args;
    const uint k = palette[0];
    if (k == 1) return;
    using namespace gsc_pal_ans;
    if (!valid(w,h,k) || (groupSize&31)) return;
    const U lane=tid&31;
    for (U i=gid*groupSize+(tid&~31u); i<w*h; i+=groupSize*groupCount) {
        const U j=i+lane;
        const U key=j<w*h?symbol(index+j,(j%w)&511,(j/w)&31,w,k):contexts*bins;
        const U peers=peersOf<13>(key);
        if (key<contexts*bins && U(firstSet(peers)-1)==lane)
            addWord(work+model+key,U(popcount(peers)));
    }
}

struct pal_ans_buildArgs {
    device uint* work;
    device const uint* palette;
};
GSC_KERNEL(pal_ans_build) {
    auto [work, palette] = args;
    const uint k = palette[0];
    if (k == 1) return;
    threadgroup uint shared[8];
    gsc_pal_ans::makeTable<true>(gid,tid,groupSize,shared,work,nullptr,k,nullptr,nullptr);
}

struct pal_ans_prepareArgs {
    device const uint* weights;
    alignas(8) uint k;
    device uint* lookup;
    device uint* error;
};
GSC_KERNEL(pal_ans_prepare) {
    auto [weights, k, lookup, error] = args;
    threadgroup uint shared[8];
    gsc_pal_ans::makeTable<false>(gid,tid,groupSize,shared,nullptr,weights,k,lookup,error);
}

// One SIMD group consumes the reverse diagonals directly. Only emitted
// words need threadgroup storage. Both tables remain in cached device memory.
struct pal_ans_encodeArgs {
    device const uchar* index;
    alignas(8) uint width;
    alignas(8) uint height;
    device const uint* palette;
    device const uint* work;
    device uchar* slots;
    device uint* sizes;
};
GSC_KERNEL(pal_ans_encode) {
    auto [index, width, height, palette, work, slots, sizes] = args;
    const uint k = palette[0];
    if (k == 1) return;
    using namespace gsc_pal_ans;
    const U lane=tid;
    if (groupSize!=256 || !valid(width,height,k) ||
        gid>=groups(width,side)*groups(height,rows)) return;
    const Region t(gid,width,height);
    const U n=t.w*t.h;
    device const B* input=index+t.y*width+t.x;
    device B* out=slots+Wide(gid)*pitch;
    threadgroup ushort pool[8192];
    threadgroup uint votes[8];
    U different=0;
    const U first=input[0];
    for (U i=lane;i<n;i+=groupSize)
        different |= input[(i/t.w)*width+i%t.w]^first;
    const bool mono=!groupAny(different!=0,votes,tid,groupSize);
    device const U* models=work+model;
    if (lane>=32) return;
    bool raw=4*t.h>=n;
    U state=low,words=0;
    for (int d=int(t.w+t.h)-2;!raw && d>=0;d-=4) {
        // Prefetch four diagonals before the dependent rANS steps.
        U symbols[4],entries[4];
        bool live[4];
        #pragma unroll
        for (U j=0;j<4;++j) {
            const bool exists=U(d)>=j;
            U diagonal=exists?U(d)-j:0;
            U lo=diagonal<t.w?0:diagonal-t.w+1, hi=min(t.h,diagonal+1);
            live[j]=exists && lane>=lo && lane<hi;
            U x=diagonal-lane;
            symbols[j]=live[j]?symbol(input+lane*width+x,x,lane,width,k):0;
        }
        #pragma unroll
        for (U j=0;j<4;++j) {
            entries[j]=models[symbols[j]];
        }
        syncLanes();
        #pragma unroll
        for (U j=0;j<4;++j) {
            bool emit=live[j] && state>=((entries[j]>>precision)<<(31-precision));
            U todo=ballot(emit);
            words+=popcount(todo);
            raw=4*t.h+2*words>=n;
            if (raw) break;
            if (emit) {
                pool[8192-words+rank(todo,lane)]=static_cast<ushort>(state);
                state>>=16;
            }
            if (live[j]) state=advance(state,entries[j]);
        }
    }
    syncLanes();
    if (raw) {
        if (!lane) {out[0]=0;sizes[gid]=n+1;}
        for(U i=lane;i<n;i+=32)out[1+i]=input[(i/t.w)*width+i%t.w];
    } else if (mono) {
        if (!lane) {out[0]=1;out[1]=B(first);sizes[gid]=2;}
    } else {
        if (!lane) {out[0]=2;sizes[gid]=1+4*t.h+2*words;}
        if (lane<t.h) put32(out+1+4*lane,state);
        for(U i=lane;i<words;i+=32)put16(out+1+4*t.h+2*i,pool[8192-words+i]);
    }
}

struct pal_ans_decodeArgs {
    device const uchar* payload;
    alignas(8) uint length;
    device const uint* offsets;
    alignas(8) uint width;
    alignas(8) uint height;
    alignas(8) uint k;
    device const uint* lookup;
    device uchar* index;
    device uint* error;
};
GSC_KERNEL(pal_ans_decode) {
    auto [payload, length, offsets, width, height, k, lookup, index, error] = args;
    threadgroup uint votes[8];
    using namespace gsc_pal_ans;
    if (!valid(width,height,k) || groupSize!=256) { fail(error); return; }
    const U blocks=groups(width,side)*groups(height,rows);
    if (gid>=blocks) return;
    const Region t(gid,width,height);
    const U n=t.w*t.h, lane=tid;
    const U begin=offsets[gid], end=offsets[gid+1];
    if (begin>=end || end>length || end-begin<2 || end-begin>n+1 ||
        (!gid && begin) || (gid+1==blocks && end!=length)) {
        fail(error); return;
    }
    device const B* src=payload+begin;
    device B* out=index+t.y*width+t.x;
    const U mode=src[0], size=end-begin;
    if (mode<=1) {
        if (size!=(mode?2u:n+1)) { fail(error); return; }
        U bad=0;
        for (U i=lane;i<n;i+=256) {
            const U value=src[mode?1:1+i];
            bad|=U(value>=k);
            out[(i/t.w)*width+i%t.w]=B(value);
        }
        if (groupAny(bad, votes, tid, groupSize)) fail(error);
        return;
    }
    const U pos=1+4*t.h;
    if (mode!=2 || size<pos || size>n || ((size-pos)&1)) { fail(error); return; }
    const U words=(size-pos)>>1;
    device const B* body=src+pos;
    if (lane>=32) return;

    U state=lane<t.h?read32(src+1+4*lane):low;
    if (simd_any(state<low || state>=0x80000000u)) { fail(error); return; }
    // One row per lane. At diagonal d the previous lane has already
    // reconstructed the pixel immediately above. No inter-warp barrier.
    U l=0,ul=0,used=0,bad=0;
    for (U d=0;d<t.w+t.h-1;++d) {
        const U x=d-lane;
        const bool live=lane<t.h && x<t.w;
        U u=simd_shuffle_up(l,1);
        if (!lane) u=0;
        const U c=above(l,u,ul);
        const U slot=state&(scale-1);
        const U entry=lookup[c*scale+slot];
        const U token=entry&255;
        bad|=live && entry==absent;
        const U freq=((entry>>8)&(scale-1))+1, start=entry>>20;
        U prev=freq*(state>>precision)+slot-start;
        const bool refill=live && prev<low;
        const U todo=ballot(refill);
        const U count=popcount(todo);
        if (count>words-used) {fail(error);return;}
        if (refill) {
            U p=used+rank(todo,lane);
            prev=(prev<<16)|read16(body+2*p);
        }
        used+=count;
        if (live) {
            l=restore(token,predict(l,u,ul),k);
            out[lane*width+x]=B(l);
            ul=u;
            state=prev;
        }
    }
    if (used!=words || simd_any(bad||state!=low)) fail(error);
}

struct gsc_chooseArgs { device const uint* palette; device uint* grid; };
GSC_KERNEL(gsc_choose) {
    uint value=args.grid[tid];
    bool indexed=args.palette[0] && !args.palette[1];
    device uint* dimensions=args.grid+gsc_metal::dispatchCount+tid*3;
    dimensions[0]=indexed==bool(value>>31) ? value&0x7fffffffu : 0;
    dimensions[1]=dimensions[2]=1;
}
struct pal_auxArgs {
    device const uint* palette;
    device const uint* weights;
    device uint* model;
    device uint* status;
};
GSC_KERNEL(pal_aux) {
    uint count=args.palette[0];
    if (!tid) args.status[1]=count;
    if (tid<count) {
        args.model[tid]=args.palette[tid+4];
        if (count>1) args.model[tid+count]=args.weights[tid];
    }
}
