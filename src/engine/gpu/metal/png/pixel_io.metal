// PNG glue between the Metal DEFLATE reader and the pixel codec. The host
// checks container structure. Metal validates CRCs and prepares samples.
namespace gsc_png {
using namespace gsc_frame;
using mica_png::Chunk;
using mica_png::Pass;
inline void big(device B* p, U v) {
    p[0]=B(v>>24); p[1]=B(v>>16); p[2]=B(v>>8); p[3]=B(v);
}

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

// PNG export uses RFC 1951 stored blocks. This keeps file writing on the
// GPU without feeding the reconstructed pixels to a host PNG encoder.
// Each threadgroup emits one block and its contribution to the zlib Adler-32.
struct gsc_png_storeArgs {
    device const B* pixels;
    alignas(8) U w;
    alignas(8) U h;
    alignas(8) U c;
    alignas(8) U stride;
    device B* out;
    device U* sums;
};
GSC_KERNEL(gsc_png_store) {
    auto [pixels, w, h, c, stride, out, sums] = args;
    U line=w*c+1,n=line*h;
    U start=gid*65535,count=min(65535u,n-start);
    device B* p=out+43+start+gid*5;
    U t=tid;
    if (!t) {
        p[0]=B(start+count==n);
        p[1]=B(count);p[2]=B(count>>8);p[3]=B(~count);p[4]=B(~(count>>8));
    }
    U a=0;
    ulong b=0;
    for (U j=t;j<count;j+=groupSize) {
        U i=start+j,y=i/line,x=i%line;
        U v=x?pixels[y*stride+x-1]:0;
        p[5+j]=B(v);
        a+=v;
        b+=static_cast<ulong>(n-i)*v;
    }
    threadgroup U sa[256],sb[256];
    sa[t]=a;sb[t]=U(b%65521);
    syncGroup();
    for (U s=128;s;s/=2) {
        if (t<s) {sa[t]+=sa[t+s];sb[t]+=sb[t+s];}
        syncGroup();
    }
    if (!t) {sums[gid*2]=sa[0]%65521;sums[gid*2+1]=sb[0]%65521;}
}
struct gsc_png_headerArgs {
    device B* out;
    alignas(8) U w;
    alignas(8) U h;
    alignas(8) U c;
    alignas(8) U blocks;
    device const U* sums;
    device const U* table;
};
GSC_KERNEL(gsc_png_header) {
    auto [out, w, h, c, blocks, sums, table] = args;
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
    device B* tail=out+45+zlen;
    big(tail,0);big(tail+4,0x49454e44u);big(tail+8,0xae426082u);
}
struct gsc_big_crcArgs {
    device B* p;
};
GSC_KERNEL(gsc_big_crc) {
    auto [p] = args; big(p,load(p)); }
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
