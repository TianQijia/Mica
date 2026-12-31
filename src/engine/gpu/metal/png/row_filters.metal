namespace mica_png {
// Rows are tightly packed. For packed palette images use channels=1 and
// width=bytes per row. An Adam7 pass is one independent non-empty job.
inline U predict(U f,U a,U b,U c){
    if(!f)return 0;
    if(f==1)return a;
    if(f==2)return b;
    if(f==3)return (a+b)>>1;
    int da=abs(int(b)-int(c)),db=abs(int(a)-int(c)),dc=abs(int(a+b)-int(2*c));
    return da<=db&&da<=dc?a:db<=dc?b:c;
}
inline bool valid(Plane j){
    if(!j.width||!j.height||!j.channels||j.channels>4||j.width>32768||j.height>32768||
       j.width*j.height>(1u<<28))return false;
    U length=j.width*j.channels*j.height;
    return j.pixels<=all-length&&j.filtered<=all-length-j.height&&j.filters<=all-j.height;
}
}

// Grid = 4*count, block = 128. One threadgroup per byte component, four cooperating
// SIMD groups. Within each 64x32 tile, lanes advance on pixel antidiagonals. The
// preceding row is already available when computing the first row of a tile.
// No synchronization or progress assumption between thread blocks is needed.
struct mica_png_unfilterArgs {
    device const uchar* filtered;
    device const mica_png::Plane* jobs;
    device uchar* pixels;
    device uchar* filters;
    device mica_png::Status* status;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_unfilter) {
    auto [filtered, jobs, pixels, filters, status, count] = args;
    using namespace mica_png;
    U id=gid/4,c=gid&3;
    if(id>=count||groupSize!=128)return;
    Plane j=jobs[id];
    if(!valid(j)){
        if(!tid&&status)compareWord(&status[id].code,0u,U(bounds));
        return;
    }
    if(c>=j.channels)return;
    // All threads in this threadgroup must take the same path through later barriers.
    threadgroup U inactive;
    if(!tid)inactive=status?addWord(&status[id].code,0u):0;
    syncGroup();
    if(inactive)return;
    threadgroup Byte tile[4][32][68];
    U lane=tid&31,warp=tid>>5;
    U w=j.width,h=j.height,stride=w*j.channels;
    device const Byte* in=filtered+j.filtered;
    device Byte* dst=pixels+j.pixels;
    bool bad=false;
    for(U y0=0;y0<h;y0+=128){
        U ty=y0+warp*32,y=ty+lane;
        U rows=ty<h?(h-ty<32?h-ty:32):0;
        U f=y<h?in[y*(stride+1)]:0;
        if(!c&&y<h)filters[j.filters+y]=Byte(f);
        bad|=f>4;
        U left=0,corner=0;
        U strips=(w+63)/64,warps=(h-y0+31)/32;
        if(warps>4)warps=4;
        for(U d=0;d<strips+warps-1;++d){
            U tx=(d-warp)*64;
            if(rows&&d>=warp&&tx<w){
                U cols=w-tx<64?w-tx:64;
                for(U yy=0;yy<rows;++yy){
                    U p=(ty+yy)*(stride+1)+1+tx*j.channels+c;
                    if(lane<cols)tile[warp][yy][lane]=in[p+lane*j.channels];
                    if(lane+32<cols)tile[warp][yy][lane+32]=in[p+(lane+32)*j.channels];
                }
                U top=ty?(ty-1)*stride+tx*j.channels+c:0;
                U a=ty&&lane<cols?dst[top+lane*j.channels]:0;
                U b=ty&&lane+32<cols?dst[top+(lane+32)*j.channels]:0;
                syncLanes();
                for(U step=0;step<cols+rows-1;++step){
                    U x=step-lane;
                    U above=simd_shuffle_up(left,1);
                    U north=from(step<32?a:b,step&31);
                    if(!lane)above=north;
                    if(lane<rows&&x<cols){
                        U value=tile[warp][lane][x];
                        value=(value+predict(f,left,above,corner))&255;
                        tile[warp][lane][x]=Byte(value);
                        corner=above;left=value;
                    }
                }
                syncLanes();
                for(U yy=0;yy<rows;++yy){
                    U p=(ty+yy)*stride+tx*j.channels+c;
                    if(lane<cols)dst[p+lane*j.channels]=tile[warp][yy][lane];
                    if(lane+32<cols)dst[p+(lane+32)*j.channels]=tile[warp][yy][lane+32];
                }
            }
            syncGroup();
        }
    }
    if(bad&&status)compareWord(&status[id].code,0u,U(pngFilter));
}

// Grid = 128*count, block = 256. Reapply the stored row choices once the
// lossless pixel decoder has reconstructed the entire original canvas.
struct mica_png_filterArgs {
    device const uchar* pixels;
    device const mica_png::Plane* jobs;
    device const uchar* filters;
    device uchar* filtered;
    device mica_png::Status* status;
    alignas(8) uint count;
};
GSC_KERNEL(mica_png_filter) {
    auto [pixels, jobs, filters, filtered, status, count] = args;
    using namespace mica_png;
    U id=gid/128;
    if(id>=count)return;
    Plane j=jobs[id];
    if(!valid(j)){
        if(!tid&&status)compareWord(&status[id].code,0u,U(bounds));
        return;
    }
    // mica_png_open validates every row filter before publishing this job.
    if(status&&status[id].code)return;
    U nc=j.channels,stride=j.width*nc;
    device const Byte* src=pixels+j.pixels;
    device Byte* dst=filtered+j.filtered;
    for(U index=(gid%128)*groupSize+tid;index<stride*j.height;index+=groupSize*128){
        U y=index/stride,x=index-y*stride;
        U f=filters[j.filters+y];
        if(!x)dst[index+y]=Byte(f);
        U left=x>=nc?src[index-nc]:0,above=y?src[index-stride]:0;
        U corner=x>=nc&&y?src[index-stride-nc]:0;
        dst[index+y+1]=Byte(src[index]-predict(f,left,above,corner));
    }
}
