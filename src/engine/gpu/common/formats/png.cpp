#include "gsc1.hpp"
#include "png.hpp"
#include "png_export.hpp"
#include "viewer.hpp"
#include "mpr1.hpp"
#include <array>
#include "../../../common/image_limits.hpp"

namespace mica::gsc::png {
namespace {
constexpr U maxFile = 512u << 20;
U big(const Byte* p) { return U(p[0]) << 24 | U(p[1]) << 16 | U(p[2]) << 8 | p[3]; }
}
ExportLayout exportLayout(U width, U height, U channels) {
    check(shlimit::dimensions(width, height) && (channels == 3 || channels == 4),
          "Invalid GSC1 PNG export dimensions");
    const Wide rows = (Wide(width) * channels + 1) * height;
    const Wide blocks = (rows + 65534) / 65535;
    const Wide compressed = rows + 5 * blocks + 6;
    const Wide bytes = 57 + compressed;
    check(bytes <= maxFile, "GSC1 PNG export would exceed 512 MiB. Use a smaller image or archive the original PNG.");
    return {U(blocks), U(compressed), U(bytes)};
}
File::File(const Byte* input, size_t bytes, Layout layout) {
    check(bytes <= maxFile, "PNG input exceeds 512 MiB");
    check(bytes >= 57 &&
          std::memcmp(input, "\211PNG\r\n\032\n", 8) == 0, "Expected a static PNG file");
    U pos = 8;
    bool started = false, ended = false;
    while (pos + 12 <= bytes) {
        const auto* p = input + pos;
        auto size = big(p);
        for (int i=4; i<8; ++i) {
            U c = p[i] & ~32u;
            check(c >= 'A' && c <= 'Z', "Invalid PNG chunk type");
        }
        check(!(p[6] & 32), "Invalid PNG reserved bit");
        auto tag = [&](const char* name) { return std::memcmp(p + 4, name, 4) == 0; };
        // GPB1 omits only IDAT data, never its length, type or CRC.
        const U stored = layout == Layout::shell && tag("IDAT") ? 0 : size;
        check(stored <= bytes - pos - 12 && chunks.size() < (1u << 20), "Invalid PNG chunk length");
        auto data = p + 8;
        chunks.push_back({pos + 4, size, UINT32_MAX});
        if (started && !tag("IDAT")) ended = true;
        if (tag("IHDR")) {
            check(pos == 8 && size == 13, "Invalid IHDR");
            width = big(data);
            height = big(data + 4);
            depth = data[8];
            type = data[9];
            adam = data[12];
            check(shlimit::dimensions(width,height) && shlimit::fits(width,height,bytes),
                  "PNG image exceeds dimensions or host memory budget");
            check(!data[10] && !data[11] && adam <= 1, "Unsupported PNG compression, filter or interlacing");
            check((type == 0 || type == 2 || type == 3 || type == 4 || type == 6) &&
                  (depth == 8 || ((type == 0 || type == 3) && (depth == 1 || depth == 2 || depth == 4))),
                  "GSC1 needs an 8-bit or packed low-depth PNG");
        } else if (!width) throw Error("PNG lacks its initial IHDR");
        else if (tag("PLTE")) {
            check(!started && !palette && !trns && type != 0 && type != 4 && size && size <= 768 && !(size % 3),
                  "Invalid PNG palette");
            palette = pos + 8;
            colors = size / 3;
            check(type != 3 || colors <= (1u << depth), "Palette exceeds PNG bit depth");
        } else if (tag("tRNS")) {
            check(!started && !trns && ((type == 3 && palette && size && size <= colors) ||
                  (type == 2 && size == 6) || (type == 0 && size == 2)), "Invalid PNG transparency");
            trns = pos + 8;
            transparency = size;
            if (type != 3) for (U i=0;i<size;i+=2)
                check(!data[i] && data[i+1] < (1u << depth), "PNG transparency out of range");
        } else if (tag("IDAT")) {
            check(!ended && (type != 3 || palette), "Invalid PNG IDAT order");
            check(size <= maxFile - compressed, "Invalid PNG stream length");
            started = true;
            chunks.back().idat = compressed;
            compressed += size;
        } else if (tag("IEND")) {
            check(!size && compressed >= 8 && pos + 12 == bytes, "Invalid PNG end");
            return;
        } else {
            check(!tag("acTL") && !tag("fcTL") && !tag("fdAT"), "Animated PNG is unsupported");
            check(p[4] & 32, "Unknown critical PNG chunk");
        }
        pos += stored + 12;
    }
    throw Error("Missing PNG end");
}
}

#ifdef MICA_GSC_DEVICE
namespace mica::gsc {
namespace {
using mica_png::Pass;
using mica_png::Plane;
using mica_png::Job;
using Report = mica_png::Status;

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
    Job j{0,f.compressed,0,bytes+rows,0,1}; // one direct-inflate checkpoint, no replay index
    ctx.upload(job.reserve(sizeof(j)),&j,sizeof(j));
    ctx.zero(state.reserve(planes.size()*sizeof(Report)),planes.size()*sizeof(Report));
    filtered.reserve(j.size);
    blockTable.reserve(sizeof(mica_png::Block)*j.capacity);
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

Bytes DeviceCodec::encodePng(const Bytes& file, Preset preset) {
    png::File f(file);
    U w=f.width, h=f.height, c=f.output(), n=w*h*c;
    auto metadata=pngmeta::collect(file,f.type,c);
    check(Wide(png::exportLayout(w,h,c).bytes)+metadata.pre.size()+metadata.post.size()<=pngmeta::limit,
          "GSC PNG export with metadata exceeds 512 MiB");
    Buffer source{ctx}, chunks{ctx}, idat{ctx}, color{ctx}, desc{ctx};
    auto input=source.reserve(file.size());
    ctx.upload(input,file.data(),file.size());
    auto count=U(f.chunks.size());
    ctx.upload(chunks.reserve(count*sizeof(png::Chunk)),f.chunks.data(),count*sizeof(png::Chunk));
    ctx.zero(status.data(),4);
    ctx.run("gsc_png_chunks",count,256,input,chunks.data(),idat.reserve(f.compressed),
             crcTable.data(),status.data());
    requireClean(ctx,status.data(),"Invalid PNG chunk CRC");
    auto dst=raw.reserve(n);
    {
        std::vector<Pass> passes;
        png::Codec pngReader(ctx);
        Device pixels;
        if (f.adam) {
            interlaced(ctx,f,idat.data(),color,passes);
            pixels=color.data();
        } else {
            png::Image image{0,f.compressed,f.depth<8?f.row(w):w,h,f.components()};
            auto rows=pngReader.decodePixels(idat.data(),f.compressed,{image});
            check(!rows[0].status,"Invalid PNG DEFLATE stream, row filter or Adler-32");
            pixels=pngReader.pixels()+rows[0].pixelOffset;
            passes.push_back({0,w,h,0,0,1,1});
        }
        if (!f.adam && !f.trns && (f.type==2 || f.type==6)) {
            ctx.copy(dst,pixels,n);
        } else {
            ctx.upload(desc.reserve(passes.size()*sizeof(Pass)),passes.data(),passes.size()*sizeof(Pass));
            ctx.run("gsc_png_pixels",U(passes.size())*128,256,input,pixels,desc.data(),
                     w,f.depth,f.type,f.colors,f.palette,f.trns,f.transparency,c,dst,status.data());
            requireClean(ctx,status.data(),"Invalid PNG palette index");
        }
    }
    source.reset();chunks.reset();idat.reset();color.reset();desc.reset();
    // Keep a device copy through decoder readback. Only the verified
    // compact frame is published by the command-line caller.
    Buffer original{ctx};
    ctx.copy(original.reserve(n),dst,n);
    auto frame=encode(n,w,h,c,w*c,preset);
    auto raster=restore(Frame::read(frame.data,frame.size),frame.data,frame.size);
    ctx.run("gsc_compare",std::min(4096u,(n+255)/256),256,raster,original.data(),n,status.data());
    requireClean(ctx,status.data(),"GSC1 GPU readback changed the input pixels");
    const Wide total=Wide(frame.size)+metadata.pre.size()+metadata.post.size()+
                     (metadata.pre.empty()&&metadata.post.empty()?0:pngmeta::overhead);
    check(total<=pngmeta::limit,"GSC image with metadata exceeds 512 MiB");
    Bytes result;
    result.reserve(size_t(total));
    result.insert(result.end(),frame.data,frame.data+frame.size);
    pngmeta::append(result,metadata);
    (void)Frame::readImageFile(result.data(),result.size());
    return result;
}

Bytes DeviceCodec::decodePng(const Bytes& stream) {
    return decodePng(stream,{});
}

Bytes DeviceCodec::decodePng(const Bytes& stream,const ReadOptions& task) {
#ifdef MICA_CUDA
    constexpr auto deviceBackend=Backend::cuda;
#else
    constexpr auto deviceBackend=Backend::metal;
#endif
    size_t rasterLength=0;
    pngmeta::Trailer metadata;
    auto f=Frame::readImageFile(stream.data(),stream.size(),&rasterLength,&metadata);
    check(f.mode!=Frame::bytes,"Expected a GSC1 image");
    (void)png::exportLayout(f.width,f.height,f.channels);
    const Wide count=(Wide(f.width)*f.channels+1)*f.height;
    auto filtered=task.tracked(deviceBackend,Phase::decoding,rasterLength,[&] {
        auto pixels=restore(f,stream.data(),rasterLength);
        auto dst=packet.reserve(size_t(count));
        ctx.run("gsc_png_adaptive_filter",f.height,256,pixels,f.width,f.channels,f.stride,dst);
        Bytes rows(size_t(count),0);
        ctx.download(rows.data(),dst,rows.size());
        return rows;
    });
    // Download completes the device work. Compression and metadata assembly
    // consume the filtered rows on the host, even during a GPU unpack.
    const auto extra=metadata.pre.size+metadata.post.size;
    return task.tracked(Backend::cpu,Phase::encoding,count+extra,[&] {
        auto bytes=pngexport::compressed(f.width,f.height,f.channels,filtered,extra);
        pngmeta::restore(bytes,metadata);
        return bytes;
    });
}
}
#endif
