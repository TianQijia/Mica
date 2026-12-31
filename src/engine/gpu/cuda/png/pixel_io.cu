// PNG glue between the CUDA DEFLATE reader and the pixel codec. The host
// checks container structure. CUDA validates CRCs and prepares samples.
namespace gsc_png {
using namespace gsc_frame;
using mica_png::Chunk;
using mica_png::Pass;
__device__ __forceinline__ void big(B* p, U v) {
    p[0]=B(v>>24); p[1]=B(v>>16); p[2]=B(v>>8); p[3]=B(v);
}

extern "C" __global__ void gsc_png_chunks(const B* src,const Chunk* list,B* z,
                                          const U* table,U* error) {
    auto c=list[blockIdx.x];
    const auto* p=src+c.offset;
    U n=c.size+4, v=0;
    for (U j=threadIdx.x*64;j<n;j+=blockDim.x*64) {
        U r=min(64u,n-j);
        v^=shift(crc(p+j,r,table),n-j-r,table);
    }
    U result=reduce(v);
    if (!threadIdx.x && __byte_perm(load(p+n),0,0x0123)!=result) atomicOr(error,16u);
    if (c.idat!=mask) for (U j=threadIdx.x;j<c.size;j+=blockDim.x) z[c.idat+j]=p[4+j];
}

// Both packed samples and Adam7 passes scatter directly to full-resolution
// RGB or straight RGBA. Preserve color values when alpha is zero.
extern "C" __global__ void gsc_png_pixels(const B* file,const B* pixels,const Pass* passes,
    U w,U depth,U type,U colors,U palette,U trns,U transparency,U channels,B* dst,U* error) {
    Pass p=passes[blockIdx.x/128];
    for (U i=(blockIdx.x%128)*blockDim.x+threadIdx.x;i<p.width*p.height;i+=128*blockDim.x) {
        U y=i/p.width, x=i-y*p.width;
        const B* src=pixels+p.base;
        U r,g,b,a=255;
        if (type==3 || type==0) {
            U stride=(p.width*depth+7)/8;
            U sample=(src[y*stride+(x*depth)/8]>>(8-depth-((x*depth)&7)))&((1u<<depth)-1);
            if (type==3) {
                if (sample>=colors) {atomicOr(error,32u);continue;}
                r=file[palette+sample*3];g=file[palette+sample*3+1];b=file[palette+sample*3+2];
                if (sample<transparency) a=file[trns+sample];
            } else {
                r=g=b=sample*255/((1u<<depth)-1);
                if (trns && sample==file[trns+1]) a=0;
            }
        } else if (type==4) {
            r=g=b=src[i*2];a=src[i*2+1];
        } else {
            U at=i*(type==6?4:3);
            r=src[at];g=src[at+1];b=src[at+2];
            if (type==6) a=src[at+3];
            if (trns && r==file[trns+1] && g==file[trns+3] && b==file[trns+5]) a=0;
        }
        U out=((p.y+y*p.dy)*w+p.x+x*p.dx)*channels;
        dst[out]=B(r);dst[out+1]=B(g);dst[out+2]=B(b);
        if (channels==4) dst[out+3]=B(a);
    }
}

// PNG export uses RFC 1951 stored blocks. This keeps file writing on the
// GPU without feeding the reconstructed pixels to a host PNG encoder.
// Each CTA emits one block and its contribution to the zlib Adler-32.
extern "C" __global__ void gsc_png_store(const B* pixels,U w,U h,U c,U stride,B* out,U* sums) {
    U line=w*c+1,n=line*h;
    U start=blockIdx.x*65535,count=min(65535u,n-start);
    B* p=out+43+start+blockIdx.x*5;
    U t=threadIdx.x;
    if (!t) {
        p[0]=B(start+count==n);
        p[1]=B(count);p[2]=B(count>>8);p[3]=B(~count);p[4]=B(~(count>>8));
    }
    U a=0;
    unsigned long long b=0;
    for (U j=t;j<count;j+=blockDim.x) {
        U i=start+j,y=i/line,x=i%line;
        U v=x?pixels[y*stride+x-1]:0;
        p[5+j]=B(v);
        a+=v;
        b+=static_cast<unsigned long long>(n-i)*v;
    }
    __shared__ U sa[256],sb[256];
    sa[t]=a;sb[t]=U(b%65521);
    __syncthreads();
    for (U s=128;s;s/=2) {
        if (t<s) {sa[t]+=sa[t+s];sb[t]+=sb[t+s];}
        __syncthreads();
    }
    if (!t) {sums[blockIdx.x*2]=sa[0]%65521;sums[blockIdx.x*2+1]=sb[0]%65521;}
}
extern "C" __global__ void gsc_png_header(B* out,U w,U h,U c,U blocks,const U* sums,const U* table) {
    U n=(w*c+1)*h,zlen=n+5*blocks+6;
    U a=1,b=n%65521;
    for (U i=0;i<blocks;++i) {a+=sums[2*i]; b+=sums[2*i+1];}
    big(out,0x89504e47u);big(out+4,0x0d0a1a0au);
    big(out+8,13);big(out+12,0x49484452u);big(out+16,w);big(out+20,h);
    out[24]=8;out[25]=c==3?2:6;out[26]=out[27]=out[28]=0;
    big(out+29,crc(out+12,17,table));
    big(out+33,zlen);big(out+37,0x49444154u);
    out[41]=120;out[42]=1;
    big(out+41+zlen-4,((b%65521)<<16)|(a%65521));
    B* tail=out+45+zlen;
    big(tail,0);big(tail+4,0x49454e44u);big(tail+8,0xae426082u);
}
extern "C" __global__ void gsc_big_crc(B* p) { big(p,load(p)); }
extern "C" __global__ void gsc_compare(const B* a,const B* b,U n,U* error) {
    for (U i=blockIdx.x*blockDim.x+threadIdx.x;i<n;i+=gridDim.x*blockDim.x)
        if (a[i]!=b[i]) {atomicOr(error,64u);return;}
}
}

// GPB1 supplies bounded, disjoint ranges of the shell or replayed stream.
extern "C" __global__ void gsc_png_assemble(const unsigned char* shell, const unsigned char* idat,
                                              const mica_png::Span* spans, unsigned char* dst) {
    const auto span = spans[blockIdx.x];
    const auto* src = (span.idat ? idat : shell) + span.source;
    for (unsigned i = threadIdx.x; i < span.bytes; i += blockDim.x)
        dst[span.destination + i] = src[i];
}
