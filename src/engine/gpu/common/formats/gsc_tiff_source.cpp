#include "gsc_tiff_source.hpp"
#include "gpb1.hpp"
#include "../../../common/image_limits.hpp"
#include "../../../archive/container/archive_hash.hpp"

namespace mica::gsc::source {
namespace {
using mica_png::Span;
constexpr size_t directoryBytes=12, stripBytes=8;
void frameShape(const TiffReplay& r,const Byte* frame,size_t n) {
    const auto f=Frame::read(frame,n);
    const auto& l=r.layout;
    const bool shape=l.channels==1?f.mode==Frame::bytes:
        f.mode!=Frame::bytes&&f.width==l.width&&f.height==l.height&&f.channels==l.channels&&
        f.stride==l.width*l.channels;
    check(shape&&f.size==l.raster,"Invalid TIFF raster frame");
}
#ifdef MICA_GSC_DEVICE
void copySpans(Context& ctx,Buffer& table,const std::vector<Span>& spans,Device shell,Device raster,Device out) {
    // Use the same native CUDA and Metal scatter kernel as GPB1. Every
    // descriptor has validated disjoint output bounds; no TIFF parsing or
    // CPU raster transcoding occurs on the submitting thread.
    constexpr size_t limit=65536;
    for(size_t i=0;i<spans.size();i+=limit){
        const U count=U(std::min(limit,spans.size()-i));
        const size_t bytes=size_t(count)*sizeof(Span);
        ctx.upload(table.reserve(bytes),spans.data()+i,bytes);
        ctx.run("gsc_png_assemble",count,128,shell,raster,table.data(),out);
    }
}
#endif
#ifdef MICA_GSC_CPU
void gather(const std::vector<Span>& spans,View shell,View raster,Bytes& output) {
    for (const auto& span:spans) {
        View src=span.idat?raster:shell;
        check(Wide(span.source)+span.bytes<=src.size && Wide(span.destination)+span.bytes<=output.size(),
              "Invalid TIFF strip span");
        std::memcpy(output.data()+span.destination,src.data+span.source,span.bytes);
    }
}
#endif
}

std::optional<TiffPrepared> prepareTiff(const Bytes& input,const TiffDigest* digest){
    if(!tiff::signature(input.data(),input.size()))return {};
    tiff::Layout layout;
    try{layout=tiff::Layout::read(input.data(),input.size());}
    catch(const Error&){return {};}
    if(!shlimit::fits(layout.width,layout.height,input.size()))return {};
    const Wide overhead=headerBytes+directoryBytes+stripBytes*layout.strips.size();
    if(overhead+52>=layout.raster)return {};
    Header h;h.sourceMarker=tiffMarker;h.method=tiffRaster;h.original=U(input.size());
    h.width=layout.width;h.height=layout.height;h.format=layout.channels|(layout.bigEndian?256u:0u);
    h.rows=layout.raster;
    h.digest=digest?*digest:shp::sha(input.data(),input.size());
    return TiffPrepared{h,tiff::prepare(input,std::move(layout))};
}

Bytes tryTiffRaster(Codec& codec,PngBatches& scratch,const Bytes& input,const TiffPrepared& prepared,bool fast) {
    const auto& l=prepared.plan.layout;
    check(input.size()==prepared.header.original&&prepared.plan.shell.size()+l.raster==input.size(),
          "Prepared TIFF source length changed");
#ifdef MICA_GSC_CPU
    if (codec.onCpu()) {
        Bytes pixels(l.raster);
        gather(prepared.plan.gather,{input.data(),input.size()},{},pixels);
        auto frame=l.channels==1?codec.encodeBytes(pixels.data(),pixels.size()):
            codec.encodeImage(pixels.data(),l.width,l.height,l.channels,0,
                              fast?Preset::fast:Preset::normal).copy();
        const Wide overhead=headerBytes+directoryBytes+stripBytes*l.strips.size();
        if (overhead+prepared.plan.shell.size()+frame.size()>=input.size()) return {};
        check(codec.decode(frame.data(),frame.size())==pixels,"TIFF CPU readback changed raster");
        return frame;
    }
#endif
#ifdef MICA_GSC_DEVICE
    auto& ctx=codec.device();
    auto attempt=[&]()->Bytes{
        scratch.makeRoom(input.size()+3ull*l.raster+(2u<<20));
        Buffer original{ctx},raster{ctx},ranges{ctx};
        ctx.upload(original.reserve(input.size()),input.data(),input.size());
        auto pixels=raster.reserve(l.raster);
        copySpans(ctx,ranges,prepared.plan.gather,original.data(),original.data(),pixels);
        auto frame=codec.encodeRaster(pixels,l.width,l.height,l.channels,!fast);
        const Wide overhead=headerBytes+directoryBytes+stripBytes*l.strips.size();
        const Wide size=overhead+prepared.plan.shell.size()+frame.size();
        if(size>=input.size())return {};
        // Decode and compare device rasters without an extra whole-image
        // CPU pass or copy. The complete original's SHA is independently
        // checked by the ordinary GSA file sink or GSC output sink.
        Buffer decoded{ctx},status{ctx};
        codec.decodeRasters({{{frame.data(),frame.size()},decoded.reserve(l.raster),l.width,l.height,l.channels}});
        ctx.zero(status.reserve(4),4);
        ctx.run("gsc_compare",std::min(4096u,(l.raster+255)/256),256,pixels,decoded.data(),l.raster,status.data());
        U code=0;ctx.download(&code,status.data(),sizeof(code));
        check(!code,"TIFF GPU raster readback changed source bytes");
        return frame;
    };
    for(int retry=0;retry<2;++retry){
        try{return attempt();}
        catch(const BudgetError&){codec.releaseScratch();scratch.makeRoom(ctx.limit);}
    }
#else
    (void)scratch;
#endif
    return {};
}

Bytes finishTiffRecipe(const TiffPrepared& prepared,const Bytes& frame){
    const auto& l=prepared.plan.layout;
    const Wide size=headerBytes+directoryBytes+stripBytes*l.strips.size()+
                    prepared.plan.shell.size()+frame.size();
    check(!frame.empty()&&size<prepared.header.original,"Unprofitable TIFF recipe");
    Bytes payload(directoryBytes+stripBytes*l.strips.size());
    put(payload.data(),U(l.strips.size()));
    put(payload.data()+4,U(prepared.plan.shell.size()));
    put(payload.data()+8,U(frame.size()));
    for(size_t i=0;i<l.strips.size();++i){
        put(payload.data()+directoryBytes+i*stripBytes,l.strips[i].offset);
        put(payload.data()+directoryBytes+i*stripBytes+4,l.strips[i].bytes);
    }
    payload.reserve(size_t(size-headerBytes));
    payload.insert(payload.end(),prepared.plan.shell.begin(),prepared.plan.shell.end());
    payload.insert(payload.end(),frame.begin(),frame.end());
    auto h=prepared.header;h.payload=U(payload.size());
    return h.write(payload);
}

Bytes storeTiffFallback(const Bytes& input,const TiffPrepared& prepared){
    check(input.size()==prepared.header.original,"Prepared TIFF original size mismatch");
    Header h;h.sourceMarker=imageMarker;h.method=raw;h.original=h.payload=prepared.header.original;
    h.format=image_source::tiff;h.digest=prepared.header.digest;
    return h.write(input);
}

TiffReplay inspectTiffRecipe(const Bytes& stream,U original,const TiffDigest* digest) {
    auto h=Header::read(stream.data(),stream.size(),stream.size());
    check(h.sourceMarker==tiffMarker&&h.method==tiffRaster&&
          (!original||h.original==original)&&(!digest||h.digest==*digest),
          "Invalid TIFF source header");
    check(h.payload>=directoryBytes&&stream.size()<h.original,"Invalid TIFF recipe length");
    const auto* p=stream.data()+headerBytes;
    const U count=word(p),shell=word(p+4),frame=word(p+8);
    const Wide table=directoryBytes+stripBytes*Wide(count);
    check(count&&count<=tiff::maxStrips&&count<=h.height&&table<=h.payload&&
          shell==h.original-h.rows&&frame&&table+shell+frame==h.payload,
          "Invalid TIFF recipe directory");
    TiffReplay r;r.header=h;
    r.layout.width=h.width;r.layout.height=h.height;r.layout.channels=h.format&255u;
    r.layout.bigEndian=bool(h.format&256u);r.layout.raster=h.rows;
    r.layout.strips.reserve(count);
    for(U i=0;i<count;++i){
        const size_t at=directoryBytes+stripBytes*i;
        r.layout.strips.push_back({word(p+at),word(p+at+4)});
    }
    r.shellAt=headerBytes+size_t(table);r.shellBytes=shell;
    r.frameAt=r.shellAt+shell;r.frameBytes=frame;
    // Validate every range before constructing a device copy descriptor.
    r.assembly=tiff::assemble(r.layout.strips,h.original,h.rows);
    frameShape(r,stream.data()+r.frameAt,r.frameBytes);
    return r;
}

Bytes restoreTiffRecipe(Codec& codec,PngBatches& scratch,const Bytes& stream,const TiffReplay& plan) {
    const auto& h=plan.header;
    check(plan.frameAt<=stream.size()&&plan.frameBytes==stream.size()-plan.frameAt&&
          plan.shellAt<=plan.frameAt&&plan.shellBytes==plan.frameAt-plan.shellAt,
          "Invalid TIFF recipe bounds");
#ifdef MICA_GSC_CPU
    if (codec.onCpu()) {
        const auto raster=codec.decodeImage(stream.data()+plan.frameAt,plan.frameBytes);
        check(raster.size==h.rows,"TIFF raster size mismatch");
        Bytes out(h.original);
        gather(plan.assembly,{stream.data()+plan.shellAt,plan.shellBytes},raster,out);
        return out;
    }
#endif
#ifdef MICA_GSC_DEVICE
    const auto& l=plan.layout;
    auto& ctx=codec.device();
    auto attempt=[&]()->Bytes {
        scratch.makeRoom(2ull*h.original+h.rows+plan.frameBytes+(2u<<20));
        Buffer raster{ctx},shell{ctx},out{ctx},ranges{ctx};
        codec.decodeRasters({{{stream.data()+plan.frameAt,plan.frameBytes},raster.reserve(h.rows),
                              l.width,l.height,l.channels}});
        ctx.upload(shell.reserve(plan.shellBytes),stream.data()+plan.shellAt,plan.shellBytes);
        auto dst=out.reserve(h.original);
        copySpans(ctx,ranges,plan.assembly,shell.data(),raster.data(),dst);
        Bytes result(h.original);
        ctx.download(result.data(),dst,result.size());
        return result;
    };
    try{return attempt();}
    catch(const BudgetError&){codec.releaseScratch();scratch.makeRoom(ctx.limit);return attempt();}
#else
    (void)scratch;
    throw Error("Missing TIFF backend");
#endif
}

void validateTiffOriginal(const Bytes& data,const TiffReplay& plan,bool hash) {
    check(data.size()==plan.header.original,"TIFF reconstructed length mismatch");
    const auto got=tiff::Layout::read(data.data(),data.size());
    check(tiff::same(got,plan.layout),"TIFF reconstructed IFD or strips mismatch");
    if(hash)check(shp::sha(data.data(),data.size())==plan.header.digest,"TIFF original SHA-256 mismatch");
}
}
