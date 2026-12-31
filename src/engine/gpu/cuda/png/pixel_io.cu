// PNG glue between the CUDA DEFLATE reader and the pixel codec. The host
// checks container structure. CUDA validates CRCs and prepares samples.
namespace gsc_png {
using namespace gsc_frame;
using mica_png::Chunk;
using mica_png::Pass;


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

// Choose the reversible PNG predictor with least signed-byte residual
// magnitude per row. Rows are independent; hidden RGB is never discarded.
extern "C" __global__ void gsc_png_adaptive_filter(const B* pixels,U w,U c,U stride,B* out) {
    U y=blockIdx.x,t=threadIdx.x,line=w*c,base=y*stride;
    U local[5]={0,0,0,0,0};
    for(U x=t;x<line;x+=blockDim.x){
        U p=pixels[base+x],a=x>=c?pixels[base+x-c]:0;
        U b=y?pixels[base+x-stride]:0,d=y&&x>=c?pixels[base+x-stride-c]:0;
        for(U f=0;f<5;++f){
            U v=(p-mica_png::predict(f,a,b,d))&255u;
            local[f]+=min(v,256u-v);
        }
    }
    __shared__ U scores[5][256],chosen;
    for(U f=0;f<5;++f)scores[f][t]=local[f];
    __syncthreads();
    for(U step=128;step;step/=2){
        if(t<step)for(U f=0;f<5;++f)scores[f][t]+=scores[f][t+step];
        __syncthreads();
    }
    B* row=out+y*(line+1);
    if(!t){
        U best=0;
        for(U f=1;f<5;++f)if(scores[f][0]<scores[best][0])best=f;
        chosen=best;row[0]=B(best);
    }
    __syncthreads();
    for(U x=t;x<line;x+=blockDim.x){
        U a=x>=c?pixels[base+x-c]:0,b=y?pixels[base+x-stride]:0;
        U d=y&&x>=c?pixels[base+x-stride-c]:0;
        row[x+1]=B(pixels[base+x]-mica_png::predict(chosen,a,b,d));
    }
}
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
