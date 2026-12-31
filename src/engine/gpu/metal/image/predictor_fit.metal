// Per-image GSC1 mode 5. Uses the shared causal features in prediction.cuh.
namespace gsc_fit {
struct FitHistory {
    U a=0,b=0,c=0,d=0,e=0,f=0;
    U ea=0,eb=0,ec=0;
    inline Neighborhood neighbors(U x,U y,U w) const {
        U t=simd_shuffle_up(b,1), ul=simd_shuffle_up(c,1);
        U ur=simd_shuffle_up(a,1), tt=simd_shuffle_up(d,2);
        U et=simd_shuffle_up(eb,1), ed=simd_shuffle_up(ec,1), er=simd_shuffle_up(ea,1);
        U ttl=simd_shuffle_up(e,2), ttr=simd_shuffle_up(c,2), tll=simd_shuffle_up(d,1);
        U ttt=simd_shuffle_up(f,3), ttll=simd_shuffle_up(f,2);
        return {{x?a:0, y?t:0, x&&y?ul:0, y&&x+1<w?ur:0, x>1?b:0, y>1?tt:0,
                x?ea:0, y?et:0, x&&y?ed:0, y&&x+1<w?er:0},
                y>1&&x?ttl:0, y>1&&x+1<w?ttr:0, x>1&&y?tll:0,
                x>2?c:0, y>2?ttt:0, x>1&&y>1?ttll:0};
    }
    inline void push(U v,U err) {
        f=e;e=d;d=c;c=b;b=a;a=v;
        ec=eb;eb=ea;ea=err;
    }
};

using Acc = ulong;
constant constexpr U terms=taps*(taps+3)/2;
inline U term(U i,U j) {
    return i*(2*taps+3-i)/2+j-i;
}
inline U at(device const B* ptr, int offset, int channels) {
    return loadPixel(ptr+offset*channels,channels);
}
inline Neighborhood around(device const B* p,U x,U y,U w,int W,U c) {
    return {{
        x?at(p,-1,c):0,y?at(p,-W,c):0,x&&y?at(p,-W-1,c):0,
        y&&x+1<w?at(p,-W+1,c):0,x>1?at(p,-2,c):0,y>1?at(p,-W*2,c):0,
        0,0,0,0},
        y>1&&x?at(p,-2*W-1,c):0,y>1&&x+1<w?at(p,-2*W+1,c):0,
        x>1&&y?at(p,-W-2,c):0,x>2?at(p,-3,c):0,y>2?at(p,-3*W,c):0,
        x>1&&y>1?at(p,-2*W-2,c):0
    };
}
// Gather sparse features once and group them for two deterministic integer
// covariance passes. The order of the samples cannot affect the 64-bit sums.
struct Sample { short f[16]; };
struct gsc_samplesArgs {
    device const B* src;
    alignas(8) U W;
    alignas(8) U Ht;
    alignas(8) U channels;
    alignas(8) U step;
    alignas(8) U n;
    device Sample* samples;
    device U* indices;
    device U* counts;
};
GSC_KERNEL(gsc_samples) {
    auto [src, W, Ht, channels, step, n, samples, indices, counts] = args;
    U k=gid%axes;
    U sample=(gid/axes)*groupSize+tid;
    if (sample>=n) return;
    U pos=sample*step;
    U x=pos%W,y=pos/W,tx=x%fitWidth,ty=y%height;
    if (!tx || !ty || y>=Ht) return;
    device const B* ptr=src+pos*channels;
    U pixel=loadPixel(ptr,channels);
    auto nb=around(ptr,tx,ty,min(fitWidth,W-x+tx),W,channels);
    auto d=nb.feature(k,pixel);
    U any=0;
    Sample stored;
    #pragma unroll
    for (U i=0;i<taps;++i) {
        stored.f[i]=short(d.f[i]);
        any|=U(d.f[i]);
    }
    if (!any) return;
    stored.f[taps]=short(channel(pixel,k)-d.baseline);
    stored.f[taps+1]=short(5120/(20+d.rough));
    stored.f[14]=stored.f[15]=0;
    U at=k*n+sample;
    samples[at]=stored;
    U slot=addWord(counts+d.group,1u);
    indices[d.group*n+slot]=at;
}
struct gsc_sample_jobsArgs {
    device const U* counts;
    device U* jobs;
};
GSC_KERNEL(gsc_sample_jobs) {
    auto [counts, jobs] = args;
    U t=tid;
    threadgroup U base[4];
    U n=t<groups*axes?(counts[t]+127)/128:0;
    U sum=n;
    for (U d=1;d<32;d*=2) {
        U other=simd_shuffle_up(sum,d);
        if ((t&31)>=d) sum+=other;
    }
    if ((t&31)==31) base[t/32]=sum;
    syncGroup();
    for (U i=0;i<t/32;++i) sum+=base[i];
    for (U j=0;j<n;++j) jobs[1+sum-n+j]=t+(j<<8);
    if (t==127) jobs[0]=sum;
}
struct gsc_accumulateArgs {
    device const Sample* samples;
    device const U* indices;
    device const U* counts;
    device const U* jobs;
    alignas(8) U n;
    alignas(8) U iteration;
    device const short* coeff;
    device Acc* moments;
};
GSC_KERNEL(gsc_accumulate) {
    auto [samples, indices, counts, jobs, n, iteration, coeff, moments] = args;
    if (gid>=jobs[0]) return;
    const U t=tid, desc=jobs[gid+1], model=desc&255, base=(desc>>8)*128;
    const U count=min(128u, counts[model]-base);
    threadgroup int tile[128][15];
    if (t<count) {
        auto example=samples[indices[model*n+base+t]];
        int delta=0;
        #pragma unroll
        for (U j=0;j<taps;++j) {
            tile[t][j]=example.f[j];
            if (iteration) delta+=int(example.f[j])*int(coeff[model*taps+j]);
        }
        int target=example.f[taps];
        tile[t][taps]=target;
        tile[t][taps+1]=iteration?max(1,256/(1+abs(target-((delta+512)>>10)))):int(example.f[taps+1]);
    }
    syncGroup();
    if (t<terms) {
        U i=0;
        #pragma unroll
        for (U j=1;j<taps;++j) i+=t>=term(j,j);
        U j=i+t-term(i,i);
        long sum=0;
        #pragma unroll 4
        for (U s=0;s<count;++s) {
            int weight=tile[s][taps+1];
            sum+=static_cast<long>(weight*tile[s][i])*tile[s][j];
        }
        // Each low-word addition reports its own wrap. The high-word
        // sums and carries commute, and the solve is a later dispatch.
        if (sum) {
            device uint* halves = (device uint*)(moments+model*terms+t);
            uint lo=uint(sum), hi=uint(Acc(sum)>>32);
            uint old=addWord(halves, lo);
            addWord(halves+1, hi+uint(old+lo<old));
        }
    }
}
// One SIMD group solves the regularized normal equations for a predictor.
struct gsc_solveArgs {
    device const long* moments;
    device short* coeff;
};
GSC_KERNEL(gsc_solve) {
    auto [moments, coeff] = args;
    const U t=tid;
    device const auto* m=moments+gid*terms;
    threadgroup float a[taps][taps+1];
    for (U i=t;i<taps*(taps+1);i+=32) {
        U r=i/(taps+1),c=i%(taps+1);
        if(c>=r) a[r][c]=float(m[term(r,c)])+(r==c?8192.:0.);
    }
    syncLanes();
    for (U i=0;i<taps;++i) {
        float inv=1./a[i][i];
        for (U j=t;j<(taps-i-1)*(taps-i);j+=32) {
            U r=i+1+j/(taps-i),c=i+1+j%(taps-i);
            if (c>=r) a[r][c]-=a[i][r]*inv*a[i][c];
        }
        syncLanes();
    }
    float rhs=t<taps ? a[t][taps] : 0.;
    for (int i=int(taps)-1;i>=0;--i) {
        int scaled=0;
        if (t==U(i)) {
            float value=max(-3072.,min(3072.,rhs*1024./a[i][i]));
            scaled=int(metal::rint(value));
            coeff[gid*taps+t]=short(scaled);
        }
        scaled=simd_shuffle(scaled,i);
        if (t<U(i)) rhs-=a[t][i]*(scaled/1024.);
    }
}

// The encoder can compute every prediction independently. Record the
// magnitude, folded residual and partial context before looking up any
// neighbors' prediction errors. Only decoding needs the wavefront.
struct Symbols { U errors, codes, low, high; };
template<bool fitted>
inline void residuals(U i,device const B* src,U W,U Ht,U channels,
                                         device Symbols* out,device const short* coeff) {
    if (i>=W*Ht) return;
    constexpr U width=fitted?fitWidth:medWidth;
    U x=i%W,y=i/W,tx=x%width,ty=y%height;
    device const B* ptr=src+i*channels;
    const auto nb=around(ptr,tx,ty,min(width,W-x+tx),W,channels);
    U pixel=loadPixel(ptr,channels);
    Symbols result{};
    U cross=0, contexts[4]{};
    int previous=0;
    #pragma unroll
    for (U k=0;k<4;++k) {
        if (k>=channels) break;
        auto f=nb.feature(k,pixel);
        int delta=(fitted && tx && ty && k<3)?f.sum(coeff):0;
        int p=clamp8(f.baseline+((delta+512)>>10));
        int v=channel(pixel,k);
        bool reverse=fitted && reverseSign(k,delta,previous);
        U z=reverse?fold(255-v,255-p):fold(v,p),mag=abs(v-p);
        previous=v-p;
        U bin=k==1||k==2?(k==1?1:4)+(cross>0)+(cross>6):(k==3?7:0);
        U label=k?2*bin+(p==0||p==255):copyGroup(nb.basic);
        U energy=min(511u,f.rough+(fitted?4u*U(abs(p-f.baseline)):0u));
        contexts[k]=energy|(label<<12);
        result.errors|=mag<<(8*k);
        result.codes|=z<<(8*k);
        if (k<2)cross+=mag*(k+1);
    }
    const U code=greenCode(nb.basic,pixel,result.errors,result.codes&255);
    if (code>=copyFirst) {
        contexts[0]|=2048;
        result.codes=code;
    }
    result.low=contexts[0]|(contexts[1]<<16);
    result.high=contexts[2]|(contexts[3]<<16);
    out[i]=result;
}
struct gsc_fit_residualsArgs {
    device const B* src;
    alignas(8) U W;
    alignas(8) U Ht;
    alignas(8) U channels;
    device Symbols* out;
    device const short* coeff;
};
GSC_KERNEL(gsc_fit_residuals) {
    auto [src, W, Ht, channels, out, coeff] = args;
    residuals<true>(gid*groupSize+tid,src,W,Ht,channels,out,coeff);
}
struct gsc_med_residualsArgs {
    device const B* src;
    alignas(8) U W;
    alignas(8) U Ht;
    alignas(8) U channels;
    device Symbols* out;
};
GSC_KERNEL(gsc_med_residuals) {
    auto [src, W, Ht, channels, out] = args;
    residuals<false>(gid*groupSize+tid,src,W,Ht,channels,out,nullptr);
}
struct gsc_fit_histogramArgs {
    alignas(8) U width;
    alignas(8) U W;
    alignas(8) U Ht;
    alignas(8) U channels;
    device const Symbols* src;
    device Record* records;
    device U* hist;
};
GSC_KERNEL(gsc_fit_histogram) {
    auto [width, W, Ht, channels, src, records, hist] = args;
    U i=gid*groupSize+tid;
    bool live=i<W*Ht;
    hist+=((i>>5)&(gsc_metal::histogramCopies-1))*models*alphabet;
    U ix=live?i:0;
    U X=ix%W,Y=ix/W,x=X%width,y=Y%height;
    U w=min(width,W-X+x);
    U el=x?src[ix-1].errors:0;
    U et=y?src[ix-W].errors:0;
    U ed=x&&y?src[ix-W-1].errors:0;
    U er=y&&x+1<w?src[ix-W+1].errors:0;
    auto a=src[ix];
    bool literal=!(a.low&2048);
    Record packed=0;
    #pragma unroll
    for (U k=0;k<4;++k) {
        if (k>=channels) break;
        U field=((k<2?a.low:a.high)>>((k&1)*16))&65535;
        U energy=(field&511)+4*(channel(el,k)+channel(et,k))+2*(channel(ed,k)+channel(er,k));
        U bucket=min(9u,31u-clz(energy+1));
        U ctx=bucket+10*(field>>12)+(k?chromaOffset:0);
        U z=(a.codes>>(8*k))&(!k?511:255);
        if (!k && literal) z&=255;
        U tok=k?token(z):greenToken(z);
        bool active=live && (literal || !k);
        U key=ctx*alphabet+tok;
        if (active) addWord(hist+key,1u);
        packed|=Record(active?((ctx<<(k?8:9))|z):skip)<<(16*k);
    }
    if(live) records[ix]=packed;
}

// Load the model once per SIMD group and range-check its signed coefficients.
struct gsc_fit_decodeArgs {
    device const B* payload;
    alignas(8) U length;
    device const U* offsets;
    alignas(8) U W;
    alignas(8) U Ht;
    alignas(8) U channels;
    device const U* lookup;
    device B* dst;
    device U* error;
    device const short* coeff;
};
GSC_KERNEL(gsc_fit_decode) {
    auto [payload, length, offsets, W, Ht, channels, lookup, dst, error, coeff] = args;
    threadgroup short local[coeffs];
    bool bad=false;
    for (U i=tid;i<coeffs;i+=32) {
        int v=coeff[i];
        bad|=v < -3072 || v > 3072;
        local[i]=short(v);
    }
    syncLanes();
    if (simd_any(bad)) {fail(error);return;}
    if (channels==3) decodeRegion<FitHistory,3>(tid,gid,groupCount,payload,length,offsets,W,Ht,lookup,dst,error,local);
    else decodeRegion<FitHistory,4>(tid,gid,groupCount,payload,length,offsets,W,Ht,lookup,dst,error,local);
}
}
