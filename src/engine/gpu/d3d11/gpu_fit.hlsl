// Each shlearn::Row has nine pairs of signed 16-bit values. A pass consists
// of two dispatches, with only the Q10 coefficients carried between passes.
Buffer<uint> rows : register(t0);
Buffer<uint> jobs : register(t1);
Buffer<uint> spans : register(t2);
RWBuffer<uint> sums : register(u0);
RWBuffer<uint> coeff : register(u1);
cbuffer Parameters : register(b0) { uint iteration; };
groupshared float x[128][17];
groupshared float wt[128];
groupshared float modelCoeff[16];

[numthreads(272,1,1)]
void accumulate(uint tid:SV_GroupIndex,uint group:SV_GroupID) {
    uint first=jobs[3*group], count=jobs[3*group+1], model=jobs[3*group+2];
    if (tid<16) {
        float c=0.0f;
        [branch] if (iteration) c=float(asint(coeff[model*16+tid]))/1024.0f;
        modelCoeff[tid]=c;
    }
    GroupMemoryBarrierWithGroupSync();
    if (tid<count) {
        uint base=9*(first+tid);
        int pair=asint(rows[base+8]);
        float target=(pair<<16)>>16;
        float activity=pair>>16;
        float error=target;
        [unroll] for (uint i=0;i<16;i++) {
            int w=asint(rows[base+(i>>1)]);
            float z=(i&1) ? (w>>16) : ((w<<16)>>16);
            x[tid][i]=z;
            if (iteration) error-=z*modelCoeff[i];
        }
        x[tid][16]=target;
        wt[tid]=iteration ? 1.0f/(0.5f+abs(error)) : 1.0f/(1.0f+0.05f*activity);
    }
    GroupMemoryBarrierWithGroupSync();
    uint r=tid/17,c=tid%17;
    if (c>=r) {
        float sum=0;
        for (uint j=0;j<count;j++) sum+=x[j][r]*wt[j]*x[j][c];
        sums[group*272+tid]=asuint(sum);
    }
}

// Cells of the augmented matrix are updated together. The two barriers
// per pivot also work on devices whose native SIMD width is smaller than 16.
groupshared float matrixCell[16][17];
[numthreads(272,1,1)]
void solve(uint tid:SV_GroupIndex,uint group:SV_GroupID) {
    uint start=spans[group*2],count=spans[group*2+1];
    uint r=tid/17,c=tid%17,at=min(r,c)*17+max(r,c);
    float v=0.0f;
    for (uint i=0;i<count;i++) v+=asfloat(sums[(start+i)*272+at]);
    // Keep the fixed 64.0 ridge for typical matrices, and scale smoothly
    // above 6.4e6 so float32 ULP cannot swallow the regularization on large
    // collinear blocks.
    if (r==c) v+=max(64.0f,v*1e-5f);
    for (uint pivot=0;pivot<16;pivot++) {
        matrixCell[r][c]=v;
        GroupMemoryBarrierWithGroupSync();
        float k=matrixCell[r][pivot];
        float u=matrixCell[pivot][c]/max(1.0f,matrixCell[pivot][pivot]);
        v=(r==pivot) ? u : v-k*u;
        GroupMemoryBarrierWithGroupSync();
    }
    if (c==16) {
        float scaled=v*1024.0f;
        // Guard non-finite outputs explicitly: SM5 clamp/max/min would
        // silently fold NaN into -3072 and bypass host range validation.
        coeff[group*16+r]=asuint(isfinite(scaled) ? int(round(clamp(scaled,-3072.0f,3072.0f))) : 4096);
    }
}
