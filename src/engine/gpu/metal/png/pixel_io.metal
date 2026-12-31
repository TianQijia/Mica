// PNG glue between the Metal DEFLATE reader and the pixel codec. The host
// checks container structure. Metal validates CRCs and prepares samples.
namespace gsc_png {
using namespace gsc_frame;
using mica_png::Chunk;
using mica_png::Pass;


struct gsc_png_chunksArgs {
    device const B* src;
    device const Chunk* list;
    device B* z;
    device const U* table;
    device U* error;
};
GSC_KERNEL(gsc_png_chunks) {
    auto [src, list, z, table, error] = args;
    auto c=list[gid];
    device const auto* p=src+c.offset;
    U n=c.size+4, v=0;
    for (U j=tid*64;j<n;j+=groupSize*64) {
        U r=min(64u,n-j);
        v^=shift(crc(p+j,r,table),n-j-r,table);
    }
    threadgroup U partial[8];
    U result=reduce(v,partial,tid);
    if (!tid && as_type<U>(as_type<uchar4>(load(p+n)).wzyx)!=result) setBits(error,16u);
    if (c.idat!=mask) for (U j=tid;j<c.size;j+=groupSize) z[c.idat+j]=p[4+j];
}

// Both packed samples and Adam7 passes scatter directly to full-resolution
// RGB or straight RGBA. Preserve color values when alpha is zero.
struct gsc_png_pixelsArgs {
    device const B* file;
    device const B* pixels;
    device const Pass* passes;
    alignas(8) U w;
    alignas(8) U depth;
    alignas(8) U type;
    alignas(8) U colors;
    alignas(8) U palette;
    alignas(8) U trns;
    alignas(8) U transparency;
    alignas(8) U channels;
    device B* dst;
    device U* error;
};
GSC_KERNEL(gsc_png_pixels) {
    auto [file, pixels, passes, w, depth, type, colors, palette, trns, transparency, channels, dst, error] = args;
    Pass p=passes[gid/128];
    for (U i=(gid%128)*groupSize+tid;i<p.width*p.height;i+=128*groupSize) {
        U y=i/p.width, x=i-y*p.width;
        device const B* src=pixels+p.base;
        U r,g,b,a=255;
        if (type==3 || type==0) {
            U stride=(p.width*depth+7)/8;
            U sample=(src[y*stride+(x*depth)/8]>>(8-depth-((x*depth)&7)))&((1u<<depth)-1);
            if (type==3) {
                if (sample>=colors) {setBits(error,32u);continue;}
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
struct gsc_png_adaptive_filterArgs {
    device const B* pixels;
    alignas(8) U w;
    alignas(8) U c;
    alignas(8) U stride;
    device B* out;
};
GSC_KERNEL(gsc_png_adaptive_filter) {
    auto [pixels,w,c,stride,out]=args;
    U y=gid,t=tid,line=w*c,base=y*stride;
    U local[5]={0,0,0,0,0};
    for(U x=t;x<line;x+=groupSize){
        U p=pixels[base+x],a=x>=c?pixels[base+x-c]:0;
        U b=y?pixels[base+x-stride]:0,d=y&&x>=c?pixels[base+x-stride-c]:0;
        for(U f=0;f<5;++f){
            U v=(p-mica_png::predict(f,a,b,d))&255u;
            local[f]+=min(v,256u-v);
        }
    }
    threadgroup U scores[5][256],chosen;
    for(U f=0;f<5;++f)scores[f][t]=local[f];
    syncGroup();
    for(U step=128;step;step/=2){
        if(t<step)for(U f=0;f<5;++f)scores[f][t]+=scores[f][t+step];
        syncGroup();
    }
    device B* row=out+y*(line+1);
    if(!t){
        U best=0;
        for(U f=1;f<5;++f)if(scores[f][0]<scores[best][0])best=f;
        chosen=best;row[0]=B(best);
    }
    syncGroup();
    for(U x=t;x<line;x+=groupSize){
        U a=x>=c?pixels[base+x-c]:0,b=y?pixels[base+x-stride]:0;
        U d=y&&x>=c?pixels[base+x-stride-c]:0;
        row[x+1]=B(pixels[base+x]-mica_png::predict(chosen,a,b,d));
    }
}
struct gsc_compareArgs {
    device const B* a;
    device const B* b;
    alignas(8) U n;
    device U* error;
};
GSC_KERNEL(gsc_compare) {
    auto [a, b, n, error] = args;
    for (U i=gid*groupSize+tid;i<n;i+=groupCount*groupSize)
        if (a[i]!=b[i]) {setBits(error,64u);return;}
}
}

// GPB1 supplies bounded, disjoint ranges of the shell or replayed stream.
struct gsc_png_assembleArgs {
    device const uchar* shell;
    device const uchar* idat;
    device const mica_png::Span* spans;
    device uchar* dst;
};
GSC_KERNEL(gsc_png_assemble) {
    const auto span = args.spans[gid];
    device const auto* src = (span.idat ? args.idat : args.shell) + span.source;
    for (uint i = tid; i < span.bytes; i += groupSize)
        args.dst[span.destination + i] = src[i];
}
