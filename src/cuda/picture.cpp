#include "codec.hpp"
#include "png_file.hpp"
#include "png_codec.hpp"
#include <array>

namespace mica::cuda {
namespace {
struct Pass { U base, width, height, x, y, dx, dy; };
struct Plane { U filtered, pixels, filters, width, height, channels; };
struct Job { U input, bytes, output, size, index, capacity; };
struct Report { U code, count, tokens, bits; };

void requireClean(Context& ctx, Device error, const char* reason) {
    U code = 0;
    ctx.download(&code, error, sizeof(code));
    check(!code, reason);
}

// Adam7 compresses all passes together in one zlib stream. Each pass resets
// its filter dependencies and has a separate compact scanline width.
void interlaced(Context& ctx, const png::File& f, Device input, Buffer& source,
                std::vector<Pass>& passes) {
    constexpr U steps[7][4] = {
        {0,0,8,8}, {4,0,8,8}, {0,4,4,8}, {2,0,4,4}, {0,2,2,4}, {1,0,2,2}, {0,1,1,2}
    };
    std::vector<Plane> planes;
    U rows=0, bytes=0;
    for (auto [x,y,dx,dy] : steps) {
        if (x>=f.width || y>=f.height) continue;
        U w=(f.width-x+dx-1)/dx, h=(f.height-y+dy-1)/dy;
        planes.push_back({bytes+rows,bytes,rows,f.depth<8?f.row(w):w,h,f.components()});
        passes.push_back({bytes,w,h,x,y,dx,dy});
        bytes+=f.row(w)*h;
        rows+=h;
    }
    Buffer job{ctx}, filtered{ctx}, blockTable{ctx}, state{ctx}, filters{ctx}, info{ctx};
    Job j{0,f.compressed,0,bytes+rows,0,64+(bytes+rows)/256+f.compressed/256};
    ctx.upload(job.reserve(sizeof(j)),&j,sizeof(j));
    ctx.zero(state.reserve(planes.size()*sizeof(Report)),planes.size()*sizeof(Report));
    filtered.reserve(j.size);
    blockTable.reserve(20ull*j.capacity);
    std::array<Report,7> reports{};
    for (U iteration=0;;++iteration) {
        check(iteration<32768,"PNG interlaced DEFLATE exceeded its work bound");
        ctx.run("mica_png_inflate",1,32,input,job.data(),filtered.data(),Device(0),
                blockTable.data(),state.data(),1u);
        ctx.download(reports.data(),state.data(),sizeof(Report));
        if (reports[0].code!=UINT32_MAX) break;
    }
    check(!reports[0].code,"Invalid interlaced PNG stream");
    ctx.upload(info.reserve(sizeof(Plane)*planes.size()),planes.data(),sizeof(Plane)*planes.size());
    ctx.run("mica_png_unfilter",U(planes.size())*4,128,filtered.data(),info.data(),source.reserve(bytes),
            filters.reserve(rows),state.data(),U(planes.size()));
    ctx.download(reports.data(),state.data(),sizeof(Report)*planes.size());
    for (auto& report:reports) check(!report.code,"Invalid interlaced PNG filter");
}
}

Bytes Codec::encodePng(const Bytes& file) {
    png::File f(file);
    U w=f.width, h=f.height, c=f.output(), n=w*h*c;
    Buffer source{cuda}, chunks{cuda}, idat{cuda}, color{cuda}, desc{cuda};
    auto input=source.reserve(file.size());
    cuda.upload(input,file.data(),file.size());
    auto count=U(f.chunks.size());
    cuda.upload(chunks.reserve(count*sizeof(png::Chunk)),f.chunks.data(),count*sizeof(png::Chunk));
    cuda.zero(status.data(),4);
    cuda.run("gsc_png_chunks",count,256,input,chunks.data(),idat.reserve(f.compressed),
             crcTable.data(),status.data());
    requireClean(cuda,status.data(),"Invalid PNG chunk CRC");
    auto dst=raw.reserve(n);
    {
        std::vector<Pass> passes;
        png::Codec pngReader(cuda);
        Device pixels;
        if (f.adam) {
            interlaced(cuda,f,idat.data(),color,passes);
            pixels=color.data();
        } else {
            png::Image image{0,f.compressed,f.depth<8?f.row(w):w,h,f.components()};
            auto rows=pngReader.decodePixels(idat.data(),f.compressed,{image});
            check(!rows[0].status,"Invalid PNG DEFLATE stream, row filter or Adler-32");
            pixels=pngReader.pixels()+rows[0].pixelOffset;
            passes.push_back({0,w,h,0,0,1,1});
        }
        if (!f.adam && !f.trns && (f.type==2 || f.type==6)) {
            cuda.copy(dst,pixels,n);
        } else {
            cuda.upload(desc.reserve(passes.size()*sizeof(Pass)),passes.data(),passes.size()*sizeof(Pass));
            cuda.run("gsc_png_pixels",U(passes.size())*128,256,input,pixels,desc.data(),
                     w,f.depth,f.type,f.colors,f.palette,f.trns,f.transparency,c,dst,status.data());
            requireClean(cuda,status.data(),"Invalid PNG palette index");
        }
    }
    source.reset();chunks.reset();idat.reset();color.reset();desc.reset();
    // Keep a device copy through decoder readback. Only the verified
    // compact frame is published by the command-line caller.
    Buffer original{cuda};
    cuda.copy(original.reserve(n),dst,n);
    auto frame=encode(n,w,h,c,w*c);
    auto raster=restore(Frame::read(frame.data(),frame.size()),frame.data(),frame.size());
    cuda.run("gsc_compare",std::min(4096u,(n+255)/256),256,raster,original.data(),n,status.data());
    requireClean(cuda,status.data(),"GSC1 GPU readback changed the input pixels");
    return frame;
}

Bytes Codec::decodePng(const Bytes& stream) {
    auto f=Frame::read(stream.data(),stream.size());
    check(f.mode!=Frame::bytes,"Expected a GSC1 image");
    auto pixels=restore(f,stream.data(),stream.size());
    auto n=(f.width*f.channels+1)*f.height;
    U blocks=(n+65534)/65535;
    U zlen=n+5*blocks+6;
    U length=57+zlen;
    check(length<=(512u<<20),"PNG export exceeds 512 MiB");
    auto dst=packet.reserve(length);
    auto partial=sums.reserve(8*blocks);
    cuda.run("gsc_png_store",blocks,256,pixels,f.width,f.height,f.channels,f.stride,dst,partial);
    cuda.run("gsc_png_header",1,1,dst,f.width,f.height,f.channels,blocks,partial,crcTable.data());
    crc(dst+37,zlen+4,0,dst+41+zlen);
    cuda.run("gsc_big_crc",1,1,dst+41+zlen);
    Bytes bytes(length);
    cuda.download(bytes.data(),dst,bytes.size());
    return bytes;
}
}
