// Last uint is padded with zero bytes on both inputs. Each subtraction
// uses two 16-bit lanes with a guard bit so a borrow cannot cross lanes.
Buffer<uint> rgb : register(t0);
Buffer<uint> prediction : register(t1);
RWBuffer<uint> output : register(u0);
cbuffer Parameters : register(b0) { uint words; };
groupshared uint anyDiff;

uint subPair(uint a,uint b) {
    return (((a&0x00ff00ffu)|0x01000100u)-(b&0x00ff00ffu))&0x00ff00ffu;
}

[numthreads(256,1,1)]
void delta(uint i:SV_DispatchThreadID,uint thread:SV_GroupIndex,uint group:SV_GroupID) {
    if (!thread) anyDiff=0;
    GroupMemoryBarrierWithGroupSync();
    if (i<words) {
        uint x=rgb[i],y=prediction[i];
        uint d=subPair(x,y)|(subPair(x>>8,y>>8)<<8);
        output[i]=d;
        if (d) InterlockedOr(anyDiff,d);
    }
    GroupMemoryBarrierWithGroupSync();
    if (!thread) output[words+group]=anyDiff;
}
