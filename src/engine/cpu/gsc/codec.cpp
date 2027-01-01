#include "internal.hpp"

namespace mica::gsc::cpu {
View Codec::encodeImage(const Byte* src,U w,U h,U channels,U stride,Preset preset) {
    if (!stride) stride=w*channels;
    wire::validateImage(w,h,channels,stride,0);
    check(src!=nullptr,"Missing GSC1 raster");
    Packet packet;
    auto& f=packet.header;
    f.width=w; f.height=h; f.channels=channels; f.stride=stride; f.size=h*stride;
    const bool tight=stride==w*channels;
    if (!tight || !palette(packet,src,workers)) {
        if (tight && f.size>=2*wire::modelSize) {
            const U threshold=preset==Preset::normal?16384u:1u<<20;
            f.mode=w>=32 && h>=16 && w*h>=threshold ? Frame::regression : Frame::predictive;
            predict(packet,src,counts,workers);
        } else {
            f.mode=Frame::tiled;
            Bytes residual(f.size);
            transform(f,src,residual.data(),false,workers);
            encodeBlocks(packet,residual.data(),f.size,false,workers);
        }
    }
    packet.finish(encoded,src);
    ++counts.encoded[f.mode];
    return {encoded.data(),encoded.size()};
}
View Codec::decodeImage(const Byte* data,size_t length) {
    const Reader reader(data,length);
    const auto& f=reader.header;
    decoded.resize(f.size);
    switch (f.mode) {
        case Frame::bytes: decodeBlocks(reader,decoded.data(),f.size,workers); break;
        case Frame::tiled: {
            Bytes residual(f.size);
            decodeBlocks(reader,residual.data(),f.size,workers);
            transform(f,residual.data(),decoded.data(),true,workers);
            break;
        }
        case Frame::palette:
        case Frame::indexed: unpalette(reader,decoded.data(),workers); break;
        case Frame::predictive:
        case Frame::regression: unPredict(reader,decoded.data(),workers); break;
        default: throw Error("Unknown GSC1 mode");
    }
    checkRaw(f,decoded.data());
    ++counts.decoded[f.mode];
    return {decoded.data(),decoded.size()};
}

// Each full 64x64 tile occupies one of four interleaved plane slots.
// Right and bottom remnants keep their exact width, including stride bytes.
void transform(const Frame& f,const Byte* src,Byte* dst,bool inverse,unsigned workers) {
    const U w=f.width,h=f.height,c=f.channels,full=(w/64)*(h/64),cols=(w+63)/64;
    check(c==3 || c==4,"Invalid GSC1 tile channels");
    parallel(wire::tiles(w,h),workers,[&](size_t job) {
        const U x0=U(job%cols)*64,y0=U(job/cols)*64;
        U tw=std::min(w-x0,64u),th=std::min(h-y0,64u),base=0,plane=tw*th;
        if (tw==64 && th==64) {
            U index=(y0/64)*(w/64)+x0/64, group=index&~3u;
            base=(c*group+index%4)*4096;
            plane=std::min(full-group,4u)*4096;
        } else {
            base=c*(th<64?y0*w+x0*th:full*4096+y0*tw);
        }
        Byte prev[64][4]{};
        for (U y=0;y<th;++y) {
            Byte delta[4]{};
            for (U x=0;x<tw;++x) {
                auto pos=(y0+y)*f.stride+(x0+x)*c;
                auto i=base+y*tw+x;
                for (U k=0;k<4 && k<c;++k) {
                    if (inverse) {
                        delta[k]+=src[i+k*plane];
                        prev[x][k]+=delta[k];
                    } else {
                        const Byte v=k==0?src[pos+1]:k==3?src[pos+3]:
                            Byte(src[pos+(k==1?0:2)]-src[pos+1]);
                        Byte d=Byte(v-prev[x][k]);
                        dst[i+k*plane]=Byte(d-delta[k]);
                        prev[x][k]=v;
                        delta[k]=d;
                    }
                }
                if (inverse) {
                    dst[pos]=Byte(prev[x][0]+prev[x][1]);
                    dst[pos+1]=prev[x][0];
                    dst[pos+2]=Byte(prev[x][0]+prev[x][2]);
                    if (c==4) dst[pos+3]=prev[x][3];
                }
            }
        }
    });
    const U width=w*c,pad=f.stride-width;
    if (pad) for (U y=0;y<h;++y) {
        U raw=y*f.stride+width, tail=h*width+y*pad;
        std::memcpy(dst+(inverse?raw:tail),src+(inverse?tail:raw),pad);
    }
}
} // namespace mica::gsc::cpu
