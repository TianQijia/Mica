// D3D11 buffers use aligned 32-bit words. Assemble unaligned loads here.
typedef Buffer<uint> Source;
typedef RWBuffer<uint> Slots;
typedef RWBuffer<uint> Table;
uint word4(Source s,uint p) {
    uint off=p>>2,shift=(p&3)*8;
    return shift ? (s[off]>>shift)|(s[off+1]<<(32-shift)) : s[off];
}
uint byteAt(Source s,uint p) { return (s[p>>2]>>((p&3)*8))&255u; }
void keepMax(Slots slots,uint i,uint value) { InterlockedMax(slots[i],value); }

#include "../archive/gpu_zstd_match.inc"

Source inputBytes : register(t0);
Slots buckets : register(u0);
RWBuffer<uint> candidates : register(u1);
cbuffer Parameters : register(b0) { uint4 config; };

[numthreads(256,1,1)]
void buildIndex(uint p:SV_DispatchThreadID) {
    indexPosition(inputBytes,buckets,config,p);
}

[numthreads(256,1,1)]
void findMatches(uint p:SV_DispatchThreadID) {
    if (p<config.x) candidates[p]=bestMatch(inputBytes,buckets,config,p);
}
