// Per-image GSC1 mode 5. Compiled after wavefront_rans.cu in the same NVRTC unit.
namespace gsc_fit {
using namespace gsc_pred;
using gsc_pred::all;
// Quantized predictors. The fit is image-local. Decoding uses signed integer
// dot products only, so reconstruction is independent of the decoding
// GPU's floating-point behavior. All operands are causal with respect to x+2y.
constexpr U taps=gsc_layout::taps, groups=gsc_layout::groups, axes=gsc_layout::channels;
constexpr U coeffs=taps*groups*axes;

struct Features {
    int f[taps];
    U group;
    int baseline;
    U rough;

    __device__ __forceinline__ int sum(const short* coeff) const {
        int result=0;
        #pragma unroll
        for (U j=0;j<taps;++j) result+=f[j]*int(coeff[group*taps+j]);
        return result;
    }
};
// The fractional prediction and the previous channel's error select the
// more probable sign first. Both are known before reading this residual.
__device__ __forceinline__ bool reverseSign(U k,int delta,int previous) {
    int fraction=((delta+512)&1023)-512;
    int guide=k==1?-previous:k==2?previous:0;
    return fraction+32*guide<0;
}
struct Neighborhood : Neighbors {
    U ttl,ttr,tll,lll,ttt,ttll;
    __device__ __forceinline__ static int weight(int g,int r,U neighbor,bool blue) {
        int delta=abs(g-channel(neighbor,0))+(blue?abs(r-color(neighbor,1)):0);
        return 8192/(delta*delta+8)+1;
    }
    __device__ __forceinline__ Features feature(U k, U pixel) const {
        int l=color(left,k),t=color(above,k),ul=color(corner,k),ur=color(right,k);
        int ll=color(west,k),tt=color(north,k);
        int med=median(l,t,ul);
        U ax=abs(l-ul)+abs(t-tt),ay=abs(t-ul)+abs(l-ll),rough=ax+ay;
        U edge=ax>ay*2?0:ay>ax*2?1:(l-ul)*(t-ul)>0?2:3;
        Features d;
        d.f[0]=l-med;d.f[1]=t-med;d.f[2]=ul-med;d.f[3]=ur-med;
        d.rough=rough;
        if (k==0 || k==3) {
            d.baseline=med;
            d.group=edge+4*((rough>4)+(rough>24)+(rough>80)+4*(med>249 || med<6));
            d.f[4]=l-ll;d.f[5]=t-tt;
            d.f[6]=t-color(ttl,k);d.f[7]=t-color(ttr,k);
            d.f[8]=ul-color(tll,k);d.f[9]=l-color(lll,k);
            d.f[10]=t-color(ttt,k);d.f[11]=ul-color(ttll,k);
        } else {
            int g=channel(pixel,0), r=color(pixel,1);
            int L=channel(left,0),T=channel(above,0),D=channel(corner,0);
            int eg=g-median(L,T,D);
            int base=g+med;
            d.baseline=base;
            d.group=k*groups+edge+4*((rough>15)+2*((base>249 || base<6)+2*(abs(eg)>4)));
            d.f[4]=eg; d.f[5]=clamp8(base)-base;
            d.f[6]=median(L+l,T+t,D+ul)-base;
            int a=weight(g,r,left,k==2), b=weight(g,r,above,k==2);
            int c=weight(g,r,corner,k==2)/2,e=weight(g,r,right,k==2)/2;
            d.f[7]=8*(a*d.f[0]+b*d.f[1]+c*d.f[2]+e*d.f[3])/(a+b+c+e);
            d.f[8]=g-L; d.f[9]=g-T;
            d.f[10]=k==2?r-color(left,1):g-D;
            d.f[11]=k==2?r-color(above,1):g-channel(right,0);
        }
        return d;
    }
    __device__ __forceinline__ Prediction predict(U k,U pixel,U cross,const short* coeff,bool interior,int previous) const {
        auto f=feature(k,pixel);
        int delta=interior && k<3?f.sum(coeff):0;
        int p=clamp8(f.baseline+((delta+512)>>10));
        U energy=f.rough+4*(channel(el,k)+channel(et,k)+abs(p-f.baseline))+2*(channel(ed,k)+channel(er,k));
        U level=min(9u,31u-__clz(energy+1));
        U border=p==0 || p==255;
        U bin=k==1||k==2?(k==1?1:4)+(cross>0)+(cross>6):(k==3?7:0);
        return {p,level+10*(border+2*bin),reverseSign(k,delta,previous)};
    }
};
struct FitHistory {
    U a=0,b=0,c=0,d=0,e=0,f=0;
    U ea=0,eb=0,ec=0;
    __device__ __forceinline__ Neighborhood neighbors(U x,U y,U w) const {
        U t=__shfl_up_sync(all,b,1), ul=__shfl_up_sync(all,c,1);
        U ur=__shfl_up_sync(all,a,1), tt=__shfl_up_sync(all,d,2);
        U et=__shfl_up_sync(all,eb,1), ed=__shfl_up_sync(all,ec,1), er=__shfl_up_sync(all,ea,1);
        U ttl=__shfl_up_sync(all,e,2), ttr=__shfl_up_sync(all,c,2), tll=__shfl_up_sync(all,d,1);
        U ttt=__shfl_up_sync(all,f,3), ttll=__shfl_up_sync(all,f,2);
        return {{x?a:0, y?t:0, x&&y?ul:0, y&&x+1<w?ur:0, x>1?b:0, y>1?tt:0,
                x?ea:0, y?et:0, x&&y?ed:0, y&&x+1<w?er:0},
                y>1&&x?ttl:0, y>1&&x+1<w?ttr:0, x>1&&y?tll:0,
                x>2?c:0, y>2?ttt:0, x>1&&y>1?ttll:0};
    }
    __device__ __forceinline__ void push(U v,U err) {
        f=e;e=d;d=c;c=b;b=a;a=v;
        ec=eb;eb=ea;ea=err;
    }
};

using Acc = unsigned long long;
constexpr U terms=taps*(taps+3)/2;
__device__ __forceinline__ U term(U i,U j) {
    return i*(2*taps+3-i)/2+j-i;
}
__device__ __forceinline__ U at(const B* ptr, int offset, int channels) {
    return loadPixel(ptr+offset*channels,channels);
}
__device__ __forceinline__ Neighborhood around(const B* p,U x,U y,U w,int W,U c) {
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
extern "C" __global__ void gsc_samples(const B* src,U W,U Ht,U channels,U step,U n,
                                       Sample* samples,U* indices,U* counts) {
    U k=blockIdx.x%axes;
    U sample=(blockIdx.x/axes)*blockDim.x+threadIdx.x;
    if (sample>=n) return;
    U pos=sample*step;
    U x=pos%W,y=pos/W,tx=x%fitWidth,ty=y%height;
    if (!tx || !ty || y>=Ht) return;
    const B* ptr=src+pos*channels;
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
    U slot=atomicAdd(counts+d.group,1u);
    indices[d.group*n+slot]=at;
}
extern "C" __global__ void gsc_sample_jobs(const U* counts,U* jobs) {
    U t=threadIdx.x;
    __shared__ U base[4];
    U n=t<groups*axes?(counts[t]+127)/128:0;
    U sum=n;
    for (U d=1;d<32;d*=2) {
        U other=__shfl_up_sync(all,sum,d);
        if ((t&31)>=d) sum+=other;
    }
    if ((t&31)==31) base[t/32]=sum;
    __syncthreads();
    for (U i=0;i<t/32;++i) sum+=base[i];
    for (U j=0;j<n;++j) jobs[1+sum-n+j]=t+(j<<8);
    if (t==127) jobs[0]=sum;
}
extern "C" __global__ void gsc_accumulate(const Sample* samples,const U* indices,
                     const U* counts,const U* jobs,U n,U iteration,const short* coeff,Acc* moments) {
    if (blockIdx.x>=jobs[0]) return;
    const U t=threadIdx.x, desc=jobs[blockIdx.x+1], model=desc&255, base=(desc>>8)*128;
    const U count=min(128u, counts[model]-base);
    __shared__ int tile[128][15];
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
    __syncthreads();
    if (t<terms) {
        U i=0;
        #pragma unroll
        for (U j=1;j<taps;++j) i+=t>=term(j,j);
        U j=i+t-term(i,i);
        long long sum=0;
        #pragma unroll 4
        for (U s=0;s<count;++s) {
            int weight=tile[s][taps+1];
            sum+=static_cast<long long>(weight*tile[s][i])*tile[s][j];
        }
        if (sum) atomicAdd(moments+model*terms+t,Acc(sum));
    }
}
// One warp solves the regularized normal equations for a predictor.
extern "C" __global__ void gsc_solve(const long long* moments,short* coeff) {
    const U t=threadIdx.x;
    const auto* m=moments+blockIdx.x*terms;
    __shared__ double a[taps][taps+1];
    for (U i=t;i<taps*(taps+1);i+=32) {
        U r=i/(taps+1),c=i%(taps+1);
        if(c>=r) a[r][c]=double(m[term(r,c)])+(r==c?8192.:0.);
    }
    __syncwarp();
    for (U i=0;i<taps;++i) {
        double inv=1./a[i][i];
        for (U j=t;j<(taps-i-1)*(taps-i);j+=32) {
            U r=i+1+j/(taps-i),c=i+1+j%(taps-i);
            if (c>=r) a[r][c]-=a[i][r]*inv*a[i][c];
        }
        __syncwarp();
    }
    double rhs=t<taps ? a[t][taps] : 0.;
    for (int i=int(taps)-1;i>=0;--i) {
        int scaled=0;
        if (t==U(i)) {
            double value=max(-3072.,min(3072.,rhs*1024./a[i][i]));
            scaled=__double2int_rn(value);
            coeff[blockIdx.x*taps+t]=short(scaled);
        }
        scaled=__shfl_sync(all,scaled,i);
        if (t<U(i)) rhs-=a[t][i]*(scaled/1024.);
    }
}

// The encoder can compute every prediction independently. Record the
// magnitude, folded residual and partial context before looking up any
// neighbors' prediction errors. Only decoding needs the wavefront.
struct Symbols { U errors, codes, low, high; };
template<bool fitted>
__device__ __forceinline__ void residuals(const B* src,U W,U Ht,U channels,
                                         Symbols* out,const short* coeff) {
    U i=blockIdx.x*blockDim.x+threadIdx.x;
    if (i>=W*Ht) return;
    constexpr U width=fitted?fitWidth:medWidth;
    U x=i%W,y=i/W,tx=x%width,ty=y%height;
    const B* ptr=src+i*channels;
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
        U label=k?2*bin+(p==0||p==255):copyGroup(nb);
        U energy=min(511u,f.rough+(fitted?4u*U(abs(p-f.baseline)):0u));
        contexts[k]=energy|(label<<12);
        result.errors|=mag<<(8*k);
        result.codes|=z<<(8*k);
        if (k<2)cross+=mag*(k+1);
    }
    const U code=greenCode(nb,pixel,result.errors,result.codes&255);
    if (code>=copyFirst) {
        contexts[0]|=2048;
        result.codes=code;
    }
    result.low=contexts[0]|(contexts[1]<<16);
    result.high=contexts[2]|(contexts[3]<<16);
    out[i]=result;
}
extern "C" __global__ void gsc_fit_residuals(const B* src,U W,U Ht,U channels,
                                              Symbols* out,const short* coeff) {
    residuals<true>(src,W,Ht,channels,out,coeff);
}
extern "C" __global__ void gsc_med_residuals(const B* src,U W,U Ht,U channels,Symbols* out) {
    residuals<false>(src,W,Ht,channels,out,nullptr);
}
extern "C" __global__ void gsc_fit_histogram(U width,U W,U Ht,U channels,const Symbols* src,
                                         Record* records,U* hist) {
    U i=blockIdx.x*blockDim.x+threadIdx.x;
    bool live=i<W*Ht;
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
        U bucket=min(9u,31u-__clz(energy+1));
        U ctx=bucket+10*(field>>12)+(k?chromaOffset:0);
        U z=(a.codes>>(8*k))&(!k?511:255);
        if (!k && literal) z&=255;
        U tok=k?token(z):greenToken(z);
        bool active=live && (literal || !k);
        U key=ctx*alphabet+tok;
        U peers=__match_any_sync(all,active?key:all);
        if (active && (threadIdx.x&31)==U(__ffs(peers)-1)) atomicAdd(hist+key,U(__popc(peers)));
        packed|=Record(active?((ctx<<(k?8:9))|z):skip)<<(16*k);
    }
    if(live) records[ix]=packed;
}

// Load the model once per warp and range-check its signed coefficients.
extern "C" __global__ void gsc_fit_decode(const B* payload,U length,const U* offsets,
                                         U W,U Ht,U channels,const U* lookup,
                                         B* dst,U* error,const short* coeff) {
    __shared__ short local[coeffs];
    bool bad=false;
    for (U i=threadIdx.x;i<coeffs;i+=32) {
        int v=coeff[i];
        bad|=v < -3072 || v > 3072;
        local[i]=short(v);
    }
    __syncwarp();
    if (__any_sync(all,bad)) {fail(error);return;}
    decodeRegion<FitHistory>(payload,length,offsets,W,Ht,channels,lookup,dst,error,local);
}
}
