// Shared Metal and HLSL shader code. The backends provide the source and
// index types, byte/word loads and atomic insertion. cfg contains the input
// length, start of the 8-byte index, search depth and match length limit.
inline uint key4(uint x) { return (x*2654435761u)>>21; }
inline uint key8(uint x,uint y) { return ((x*2246822519u)^(y*3266489917u))>>17; }

inline void indexPosition(Source src,Slots slots,uint4 cfg,uint p) {
    if (p+4>cfg.x) return;
    uint a=word4(src,p);
    if (p && (p&1023)) {
        if (a==word4(src,p-1)) return;
    }
    uint slot=(p>>10)*2048+key4(a);
    keepMax(slots,slot,~p);
    if (p+8<=cfg.x) {
        slot=cfg.y+(p>>15)*32768+key8(a,word4(src,p+4));
        keepMax(slots,slot,~p);
    }
}

inline uint extendMatch(Source src,uint p,uint q,uint stop,uint best) {
    uint len=4;
    while (len+4<=stop && word4(src,q+len)==word4(src,p+len)) len+=4;
    while (len<stop && byteAt(src,q+len)==byteAt(src,p+len)) ++len;
    uint dist=p-q;
    if (len>(best>>21) || (len==(best>>21) && dist<(best&2097151u)))
        return (len<<21)|dist;
    return best;
}

inline uint tryMatch(Source src,uint p,uint q,uint key,uint stop,uint best) {
    if (q>=p) return best;
    if (word4(src,q)!=key) return best;
    return extendMatch(src,p,q,stop,best);
}

inline uint bestMatch(Source src,Table table,uint4 cfg,uint p) {
    if (!p || p+4>cfg.x) return 0;
    uint a=word4(src,p),stop=min(cfg.x-p,cfg.w),best=0;
    // The previous position is known to be valid here. Inlining a second
    // unsigned p-1 >= p check can eliminate this path in the SM5 compiler.
    if (a==word4(src,p-1)) best=extendMatch(src,p,p-1,stop,best);
    uint base=(p>>10)*2048+key4(a);
    for (uint j=0;j<cfg.z && j<=(p>>10) && (best>>21)<stop;++j)
        best=tryMatch(src,p,~table[base-j*2048],a,stop,best);
    if (p+8<=cfg.x && (best>>21)<stop) {
        base=cfg.y+(p>>15)*32768+key8(a,word4(src,p+4));
        for (uint k=0;k<cfg.z && k<=(p>>15) && (best>>21)<stop;++k)
            best=tryMatch(src,p,~table[base-k*32768],a,stop,best);
    }
    return best;
}
