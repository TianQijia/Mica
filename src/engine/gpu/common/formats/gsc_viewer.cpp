#include "gsc_viewer.hpp"
#include "gpb1.hpp"
#include "gsc_common_source.hpp"
#include "gsc_source.hpp"
#include "../../../archive/container/jobs.hpp"
#include "../../../common/file_io.hpp"
#include <cstdio>
#include <memory>
#ifdef _WIN32
#include <io.h>
#else
#include <sys/stat.h>
#endif

namespace mica::gsc {
namespace {
namespace fs = std::filesystem;
using std::string;

// Read fixed fields without CRT/iostream read-ahead. The same open file is
// retained for an optional decode, including the exact header we inspected.
class Input {
    struct Closer {
        void operator()(std::FILE* stream) const noexcept { std::fclose(stream); }
    };
    std::unique_ptr<std::FILE,Closer> file;
    std::array<Byte,source::headerBytes> prefix{};
    size_t used = 0;
    void readTo(size_t end) {
        check(std::fread(prefix.data()+used,1,end-used,file.get())==end-used,
              "Truncated GSC1 header");
        used=end;
    }
public:
    U length=0;
    std::optional<source::Header> header;
    Frame frame{};

    explicit Input(const fs::path& path) {
        const auto name=shfile::inputPath(path);
#ifdef _WIN32
        file.reset(_wfopen(name.c_str(), L"rb"));
#else
        file.reset(std::fopen(name.c_str(),"rb"));
#endif
        check(file && std::setvbuf(file.get(),nullptr,_IONBF,0)==0,"Cannot open GSC1 input");
        const size_t count=std::fread(prefix.data(),1,4,file.get());
        check(!std::ferror(file.get()), "Cannot read GSC1 signature");
        if (count!=4 || source::word(prefix.data())!=source::magic) return;
        used=4;
#ifdef _WIN32
        const auto size=_filelengthi64(_fileno(file.get()));
#else
        struct stat status{};
        check(::fstat(::fileno(file.get()),&status)==0,"Cannot stat GSC1 input");
        const auto size=status.st_size;
#endif
        check(size>0 && Wide(size)<=source::maxStream,"Invalid GSC1 file length");
        length=U(size);
        readTo(sizeof(Frame));
        if (source::exact(prefix.data(),used)) {
            readTo(source::headerBytes);
            header=source::Header::read(prefix.data(),used,length);
            if (header->sourceMarker==source::marker) validatePng(*header);
        } else frame=Frame::readHeader(prefix.data(),used,length);
    }

    Bytes load(const ReadOptions& options, bool payloadOnly=false) {
        options.checkpoint();
        Bytes stream(length-(payloadOnly?used:0));
        size_t at=0;
        if (!payloadOnly) {
            std::copy_n(prefix.data(),used,stream.data());
            at=used;
        }
        while (at<stream.size()) {
            const size_t n=std::min<size_t>(1u<<20,stream.size()-at);
            check(std::fread(stream.data()+at,1,n,file.get())==n,"Truncated GSC1 input");
            at+=n;
            options.checkpoint();
        }
        check(std::fgetc(file.get())==EOF && !std::ferror(file.get()),"GSC1 input changed");
        return stream;
    }
private:
    static void validatePng(const source::Header& h) {
        const U d=h.format&255u, type=(h.format>>8)&255u, adam=h.format>>16;
        const U channels=type==6?4:type==2?3:type==4?2:1;
        check(shlimit::dimensions(h.width,h.height) && adam<=1 &&
              (type==0 || type==2 || type==3 || type==4 || type==6) &&
              (d==8 || ((type==0 || type==3) && (d==1 || d==2 || d==4))) &&
              h.rows==((Wide(h.width)*channels*d+7)/8+1)*h.height,
              "Invalid GSC1 PNG geometry");
        if (h.method==source::recipe)
            check(!adam && h.rows<=source::maxRows && h.original<=source::maxBatch,
                  "Invalid GSC1 PNG recipe bounds");
        if (h.method==source::bytes)
            check(h.original<=wire::maxBytes,"Invalid GSC1 PNG byte frame length");
    }
};

Bytes original(Input& input, const ReadOptions& options) {
    check(bool(input.header),"A GSC1 raster has no original file");
    const auto& h=*input.header;
    options.requireBytes(h.original);
    if (h.method==source::raw && h.sourceMarker!=source::imageMarker) {
        auto raw=input.load(options,true);
        source::validateOriginal(h,raw);
        return raw;
    }
    auto stream=input.load(options);
    if (h.sourceMarker==source::imageMarker) return source::decodeCommonImage(stream);
    Codec codec(options.backend,options.jobs);
    source::Session session(codec);
    if (h.sourceMarker==source::tiffMarker) {
        const auto plan=source::inspectTiffRecipe(stream);
        auto data=session.decodeTiff(stream,plan);
        options.checkpoint();
        source::validateTiffOriginal(data,plan);
        return data;
    }
    std::vector<Bytes> records;
    records.push_back(std::move(stream));
    auto result=session.decode(records);
    return std::move(result.front());
}

Preview render(Input& input, const ReadOptions& options) {
    if (!input.header) {
        const auto& f=input.frame;
        check(f.mode!=Frame::bytes,"Cannot preview a GSC1 byte frame");
        options.requireBytes(f.size);
        auto stream=input.load(options);
        Codec codec(options.backend,options.jobs);
        auto pixels=codec.decode(stream.data(),stream.size());
        check(pixels.size()==f.size,"Invalid GSC1 raster length");
        return {std::move(pixels),f.width,f.height,f.channels,f.stride,false};
    }
    const auto& h=*input.header;
    if (h.method==source::bmpRaster) {
        options.requireBytes(Wide(h.width)*h.height*3);
        auto stream=input.load(options);
        Codec codec(options.backend,options.jobs);
        return source::previewBmp(codec,stream,h.original,h.digest,options);
    }
    if (h.method==source::recipe) {
        options.requireBytes(std::min(h.original,h.rows-h.height));
        auto packet=input.load(options,true);
        Codec codec(options.backend,options.jobs);
        PngBatches batch(codec);
        auto views=batch.preview(packet,{h.original},{true},options);
        auto& image=views.front();
        if (image.pixels()) {
            const U type=image.channels==4?6:2;
            check(h.width==image.width && h.height==image.height && h.format==(8u|(type<<8)),
                  "GSC1 PNG header and raster disagree");
        } else {
            source::validateOriginal(h,image.data);
            image.originalVerified=true;
        }
        return std::move(image);
    }
    // Opaque formats and TIFF need the original orientation, photometric
    // and alpha metadata. Let a native reader apply those in memory.
    return {original(input,options),0,0,0,0,true};
}
} // namespace

std::optional<Inspection> tryInspect(const fs::path& path) {
    const Input input(path);
    if (!input.length) return {};
    if (!input.header) {
        const auto& f=input.frame;
        return Inspection{"FRAME","","",sizeof(Frame),input.length,f.size,f.payload,
                          f.width,f.height,f.mode};
    }
    const auto& h=*input.header;
    const char* record=h.sourceMarker==source::marker?"SRC1":
                       h.sourceMarker==source::bmpMarker?"BMP1":
                       h.sourceMarker==source::tiffMarker?"TIF1":"IMG1";
    string digest;
    digest.reserve(64);
    for (Byte b : h.digest) {
        constexpr char digits[]="0123456789abcdef";
        digest.push_back(digits[b>>4]);
        digest.push_back(digits[b&15]);
    }
    return Inspection{record,source::sourceExtension(h),std::move(digest),source::headerBytes,
                      input.length,h.original,h.payload,h.width,h.height,h.method};
}

Inspection inspect(const fs::path& path) {
    auto result=tryInspect(path);
    check(bool(result),"Missing GSC1 signature");
    return std::move(*result);
}

string inspectJson(const Inspection& info) {
    // Text fields contain only format constants and hex digits.
    auto text=[](const string& s) {
        if (s.empty()) return string("null");
        check(s.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.")==string::npos,
              "Invalid GSC1 inspection value");
        return '"'+s+'"';
    };
    auto dimension=[](U n){ return n?std::to_string(n):"null"; };
    return "{\"version\":1,\"format\":\"GSC1\",\"contentVerified\":false,\"record\":"+text(info.record)+
           ",\"method\":"+std::to_string(info.method)+
           ",\"headerBytes\":"+std::to_string(info.headerBytes)+
           ",\"original\":"+std::to_string(info.original)+
           ",\"packed\":"+std::to_string(info.packed)+
           ",\"payload\":"+std::to_string(info.payload)+
           ",\"width\":"+dimension(info.width)+",\"height\":"+dimension(info.height)+
           ",\"extension\":"+text(info.extension)+",\"sha256\":"+text(info.sha256)+"}";
}

Bytes readOriginal(const fs::path& path, const ReadOptions& options) {
    options.checkpoint();
    check(options.jobs && options.jobs<=shjobs::limit,"Invalid GSC1 job count");
    Input input(path);
    check(input.length,"Missing GSC1 signature");
    auto data=original(input,options);
    options.checkpoint();
    return data;
}

Preview preview(const fs::path& path, const ReadOptions& options) {
    options.checkpoint();
    check(options.jobs && options.jobs<=shjobs::limit,"Invalid GSC1 job count");
    Input input(path);
    check(input.length,"Missing GSC1 signature");
    auto image=render(input,options);
    options.checkpoint();
    return image;
}
} // namespace mica::gsc
