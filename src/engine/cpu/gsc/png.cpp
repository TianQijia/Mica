#include "codec.hpp"
#include "mpr1.hpp"
#include "../../gpu/common/formats/png.hpp"
#include "../../gpu/common/formats/png_export.hpp"
#include <array>
#include <cstdlib>

namespace mica::gsc::cpu {
namespace {
U predictor(U filter,U l,U u,U ul) {
    switch (filter) {
        case 0:return 0;
        case 1:return l;
        case 2:return u;
        case 3:return (l+u)/2;
        case 4: {
            int a=std::abs(int(u)-int(ul)),b=std::abs(int(l)-int(ul));
            int c=std::abs(int(l)+int(u)-2*int(ul));
            return a<=b && a<=c?l:b<=c?u:ul;
        }
        default:throw Error("Invalid PNG filter");
    }
}

using mica_png::Pass;
std::vector<Pass> adamPasses(const png::File& f) {
    constexpr U steps[][4]={{0,0,8,8},{4,0,8,8},{0,4,4,8},{2,0,4,4},{0,2,2,4},{1,0,2,2},{0,1,1,2}};
    std::vector<Pass> passes;
    Wide base=0;
    for (auto [x,y,dx,dy]:steps) {
        if (x>=f.width || y>=f.height) continue;
        U w=(f.width-x+dx-1)/dx,h=(f.height-y+dy-1)/dy;
        passes.push_back({U(base),w,h,x,y,dx,dy});
        base+=Wide(f.row(w))*h;
        check(base<=pngmeta::limit,"Adam7 raster exceeds the PNG limit");
    }
    return passes;
}

Bytes interlaced(const Bytes& idat,const png::File& f,const std::vector<Pass>& passes) {
    Wide length=0;
    U rows=0;
    for (const auto& p:passes) {
        length+=Wide(f.row(p.width)+1)*p.height;
        rows+=p.height;
    }
    check(length<=pngmeta::limit,"Adam7 stream exceeds the PNG limit");
    Bytes raw(size_t(length),0);
    z_stream z{};
    check(inflateInit(&z)==Z_OK,"Cannot initialize PNG inflater");
    struct Reset { z_stream& z; ~Reset(){inflateEnd(&z);} } reset{z};
    z.next_in=const_cast<Byte*>(idat.data());
    z.avail_in=uInt(idat.size());
    z.next_out=raw.data();
    z.avail_out=uInt(raw.size());
    check(inflate(&z,Z_FINISH)==Z_STREAM_END && !z.avail_in && !z.avail_out,
          "Invalid Adam7 PNG stream or checksum");
    // Compact in place, dropping row tags. Trace dependencies never cross passes.
    U in=0,out=0,bpp=f.components();
    for (const auto& pass:passes) {
        const U width=f.row(pass.width);
        for (U y=0;y<pass.height;++y) {
            U mode=raw[in++];
            for (U x=0;x<width;++x) {
                U l=x>=bpp?raw[out-bpp]:0,u=y?raw[out-width]:0;
                U ul=y && x>=bpp?raw[out-width-bpp]:0;
                raw[out]=Byte(raw[in]+predictor(mode,l,u,ul));
                ++in;++out;
            }
        }
    }
    raw.resize(raw.size()-rows);
    return raw;
}

Bytes samples(const png::File& f,const Bytes& file) {
    Bytes idat;
    idat.reserve(f.compressed);
    for (auto chunk:f.chunks) {
        auto* head=file.data()+chunk.offset;
        check(U(crc32(0,head,4+chunk.size))==pngmeta::big(head+4+chunk.size),"Invalid PNG chunk CRC");
        if (chunk.idat!=UINT32_MAX)
            idat.insert(idat.end(),head+4,head+4+chunk.size);
    }
    auto passes=f.adam?adamPasses(f):std::vector<Pass>{{0,f.width,f.height,0,0,1,1}};
    Bytes raw=f.adam?interlaced(idat,f,passes):
        mpr1::decodePixels(idat,f.depth<8?f.row(f.width):f.width,f.height,f.components());
    if (!f.adam && !f.trns && (f.type==2 || f.type==6)) return raw;
    const U c=f.output();
    Bytes out(f.width*f.height*c);
    for (const auto& pass:passes) {
        const U width=f.row(pass.width);
        for (U y=0;y<pass.height;++y) {
            const auto* row=raw.data()+pass.base+y*width;
            for (U x=0;x<pass.width;++x) {
                auto* dst=out.data()+((pass.y+y*pass.dy)*f.width+pass.x+x*pass.dx)*c;
                U alpha=255;
                if (f.type==0 || f.type==3) {
                    U bit=x*f.depth, mask=(1u<<f.depth)-1;
                    U v=(row[bit/8]>>(8-f.depth-bit%8))&mask;
                    if (f.type==0) {
                        dst[0]=dst[1]=dst[2]=Byte(255*v/mask);
                        if (f.trns && v==file[f.trns+1]) alpha=0;
                    } else {
                        check(v<f.colors,"Invalid PNG palette index");
                        std::memcpy(dst,file.data()+f.palette+3*v,3);
                        if (v<f.transparency) alpha=file[f.trns+v];
                    }
                } else if (f.type==4) {
                    dst[0]=dst[1]=dst[2]=row[2*x];
                    alpha=row[2*x+1];
                } else {
                    const Byte* p=row+f.components()*x;
                    std::memcpy(dst,p,3);
                    if (f.type==6) alpha=p[3];
                    else if (f.trns && p[0]==file[f.trns+1] && p[1]==file[f.trns+3] && p[2]==file[f.trns+5])
                        alpha=0;
                }
                if (c==4) dst[3]=Byte(alpha);
            }
        }
    }
    return out;
}
} // namespace

Bytes Codec::encodePng(const Bytes& file,Preset preset) {
    const png::File f(file);
    const U c=f.output();
    auto metadata=pngmeta::collect(file,f.type,c);
    check(Wide(png::exportLayout(f.width,f.height,c).bytes)+metadata.pre.size()+metadata.post.size()<=pngmeta::limit,
          "GSC PNG export with metadata exceeds 512 MiB");
    Bytes raw=samples(f,file);
    const auto packet=encodeImage(raw.data(),f.width,f.height,c,0,preset);
    auto restored=decodeImage(packet.data,packet.size);
    check(raw.size()==restored.size && !std::memcmp(raw.data(),restored.data,restored.size),
          "SPD2 CPU readback changed the input pixels");
    Bytes out=packet.copy();
    pngmeta::append(out,metadata);
    (void)Frame::readImageFile(out.data(),out.size());
    return out;
}

Bytes Codec::decodePng(const Bytes& stream) {
    size_t length=0;
    pngmeta::Trailer trailer;
    auto f=Frame::readImageFile(stream.data(),stream.size(),&length,&trailer);
    check(f.mode!=Frame::bytes,"Expected a GSC1 image");
    (void)png::exportLayout(f.width,f.height,f.channels);
    auto raw=decodeImage(stream.data(),length);
    const U width=f.width*f.channels;
    Bytes filtered(size_t(width+1)*f.height);
    // Use an adaptive signed-byte sum for each row, without modifying source
    // colour samples or premultiplying alpha.
    Bytes row(width);
    for (U y=0;y<f.height;++y) {
        const auto* p=raw.data+y*f.stride;
        auto* dest=filtered.data()+size_t(width+1)*y;
        U best=UINT32_MAX;
        for (U mode=0;mode<5;++mode) {
            U cost=0;
            for (U i=0;i<width;++i) {
                U l=i>=f.channels?p[i-f.channels]:0;
                U u=y?(p-f.stride)[i]:0;
                U ul=y && i>=f.channels?(p-f.stride)[i-f.channels]:0;
                U v=Byte(p[i]-predictor(mode,l,u,ul));
                row[i]=Byte(v);cost+=std::min(v,256-v);
            }
            if (cost<best) {
                best=cost;dest[0]=Byte(mode);
                std::memcpy(dest+1,row.data(),width);
            }
        }
    }
    auto png=pngexport::compressed(f.width,f.height,f.channels,filtered,trailer.pre.size+trailer.post.size);
    pngmeta::restore(png,trailer);
    return png;
}
} // namespace mica::gsc::cpu
