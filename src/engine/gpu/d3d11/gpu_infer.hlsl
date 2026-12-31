// CXM1 integer inference for PYM1 and PYF1. The GPU layout matches
// shpyr::Model. Sixteen threads own a sample and eight samples share a
// workgroup. Use group memory instead of assuming any vendor's wave size.
Buffer<uint> features : register(t0);
Buffer<uint> model : register(t3);
RWBuffer<uint> logits : register(u0);
cbuffer Parameters : register(b0) { uint count; };
groupshared int values[8][48];

int inputByte(uint i) {
    return asint(features[i>>2]<<(24-8*(i&3)))>>24;
}

void storeValues(uint row,uint lane,int3 x) {
    values[row][lane]=x.x;
    values[row][lane+16]=x.y;
    values[row][lane+32]=x.z;
    GroupMemoryBarrierWithGroupSync();
}

int3 hidden(uint row,uint lane,uint offset) {
    uint b=offset+1536+4*lane;
    int3 sum=asint(uint3(model[b],model[b+1],model[b+2]));
    [loop] for (uint j=0;j<48;j++) {
        uint p=offset+2*(16*j+lane);
        int xy=asint(model[p]),z=asint(model[p+1]);
        int3 w=int3((xy<<16)>>16,xy>>16,(z<<16)>>16);
        sum+=w*values[row][j];
    }
    GroupMemoryBarrierWithGroupSync();
    return sum;
}

[numthreads(128,1,1)]
void infer(uint tid:SV_GroupIndex,uint group:SV_GroupID) {
    uint lane=tid&15,row=tid>>4,sampleIndex=group*8+row;
    uint base=sampleIndex*48+lane;
    int3 x=0;
    if (sampleIndex<count)
        x=int3(inputByte(base),inputByte(base+16),inputByte(base+32));
    storeValues(row,lane,x);
    storeValues(row,lane,clamp((hidden(row,lane,0)+256)>>9,0,4096));
    storeValues(row,lane,clamp((hidden(row,lane,1600)+512)>>10,0,4096));
    int2 sum=asint(uint2(model[3968+2*lane],model[3969+2*lane]));
    [loop] for (uint j=0;j<48;j++) {
        int w=asint(model[3200+16*j+lane]);
        sum+=int2((w<<16)>>16,w>>16)*values[row][j];
    }
    int2 q=clamp((sum+1024)>>11,-16000,16000);
    GroupMemoryBarrierWithGroupSync();
    values[row][lane]=q.x;
    values[row][lane+16]=q.y;
    GroupMemoryBarrierWithGroupSync();
    if (sampleIndex<count)
        logits[sampleIndex*16+lane]=(asuint(values[row][2*lane])&65535u)
                                  |(asuint(values[row][2*lane+1])<<16);
}
