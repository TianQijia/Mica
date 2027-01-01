#include "gsc_viewer.hpp"
#include "viewer_progress.hpp"
#include "gpb1.hpp"
#include "gsc_common_source.hpp"
#include "gsc_source.hpp"
#include "../../../archive/container/archive_hash.hpp"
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
constexpr size_t ioChunk = 1u << 20;

void begin(const ReadOptions& options) {
    if (options.usage) *options.usage = {};
    options.checkpoint();
    check(options.jobs && options.jobs<=shjobs::limit,"Invalid GSC1 job count");
    options.report(Phase::scanning);
}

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

    explicit Input(const fs::path& path, bool sourceFile=false) {
        const auto name=shfile::inputPath(path);
#ifdef _WIN32
        file.reset(_wfopen(name.c_str(), L"rb"));
#else
        file.reset(std::fopen(name.c_str(),"rb"));
#endif
        check(file && std::setvbuf(file.get(),nullptr,_IONBF,0)==0,"Cannot open GSC1 input");
        if (!sourceFile) {
            const size_t count=std::fread(prefix.data(),1,4,file.get());
            check(!std::ferror(file.get()), "Cannot read GSC1 signature");
            if (count!=4 || source::word(prefix.data())!=source::magic) return;
            used=4;
        }
#ifdef _WIN32
        const auto size=_filelengthi64(_fileno(file.get()));
#else
        struct stat status{};
        check(::fstat(::fileno(file.get()),&status)==0,"Cannot stat GSC1 input");
        const auto size=status.st_size;
#endif
        check(size>0 && Wide(size)<=(sourceFile?source::maxOriginal:source::maxStream),
              "Invalid GSC1 input length");
        length=U(size);
        if (sourceFile) return;
        readTo(sizeof(Frame));
        if (source::exact(prefix.data(),used)) {
            readTo(source::headerBytes);
            header=source::Header::read(prefix.data(),used,length);
            if (header->sourceMarker==source::marker) validatePng(*header);
        } else frame=Frame::readHeader(prefix.data(),used,length);
    }

    Bytes load(const ReadOptions& options, bool payloadOnly=false) {
        options.report(Phase::reading,used,length);
        Bytes stream(length-(payloadOnly?used:0));
        size_t at=0;
        if (!payloadOnly) {
            std::copy_n(prefix.data(),used,stream.data());
            at=used;
        }
        options.tracked(Backend::cpu,Phase::reading,length,[&]{
            while (at<stream.size()) {
                const size_t n=std::min(ioChunk,stream.size()-at);
                check(std::fread(stream.data()+at,1,n,file.get())==n,"Truncated GSC1 input");
                at+=n;
                options.report(Phase::reading,at+(payloadOnly?used:0),length);
            }
            check(std::fgetc(file.get())==EOF && !std::ferror(file.get()),"GSC1 input changed");
        });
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

Bytes original(Input& input, const ReadOptions& options, ImageResult* disk=nullptr) {
    check(bool(input.header),"A GSC1 raster has no original file");
    const auto& h=*input.header;
    if (!disk) options.requireBytes(h.original);
    if (h.sourceMarker==source::imageMarker) {
        auto payload=input.load(options,true);
        options.report(h.method==source::raw?Phase::verifying:Phase::decoding);
        return source::decodeCommonPayload(h,std::move(payload),options);
    }
    if (h.method==source::raw) {
        auto raw=input.load(options,true);
        options.report(Phase::verifying);
        options.tracked(Backend::cpu,Phase::verifying,h.original,[&]{source::validateOriginal(h,raw);});
        return raw;
    }
    auto stream=input.load(options);
    options.report(Phase::decoding);
    Codec codec(options.backend,options.jobs);
    DeviceUsage usage(options,codec);
    if (disk) disk->backend=codec.backend();
    source::Session session(codec);
    if (h.sourceMarker==source::tiffMarker) {
        const auto plan=source::inspectTiffRecipe(stream);
        auto data=options.tracked(codec.backend(),Phase::decoding,stream.size(),[&]{
            return session.decodeTiff(stream,plan);
        });
        options.report(Phase::verifying);
        options.tracked(Backend::cpu,Phase::verifying,h.original,[&]{source::validateTiffOriginal(data,plan);});
        return data;
    }
    std::vector<Bytes> records;
    records.push_back(std::move(stream));
    auto result=session.decode(records,options);
    return std::move(result.front());
}

Preview render(Input& input, const ReadOptions& options) {
    if (!input.header) {
        const auto& f=input.frame;
        check(f.mode!=Frame::bytes,"Cannot preview a GSC1 byte frame");
        options.requireBytes(f.size);
        auto stream=input.load(options);
        options.report(Phase::decoding);
        Codec codec(options.backend,options.jobs);
        DeviceUsage usage(options,codec);
        auto pixels=options.tracked(codec.backend(),Phase::decoding,stream.size(),[&]{
            return codec.decode(stream.data(),stream.size());
        });
        check(pixels.size()==f.size,"Invalid GSC1 raster length");
        return {std::move(pixels),f.width,f.height,f.channels,f.stride,false};
    }
    const auto& h=*input.header;
    if (h.method==source::bmpRaster) {
        options.requireBytes(Wide(h.width)*h.height*3);
        auto stream=input.load(options);
        options.report(Phase::decoding);
        Codec codec(options.backend,options.jobs);
        DeviceUsage usage(options,codec);
        return source::previewBmp(codec,stream,h.original,h.digest,options);
    }
    if (h.method==source::recipe) {
        options.requireBytes(std::min(h.original,h.rows-h.height));
        auto packet=input.load(options,true);
        options.report(Phase::decoding);
        Codec codec(options.backend,options.jobs);
        DeviceUsage usage(options,codec);
        PngBatches batch(codec);
        auto views=batch.preview(packet,{h.original},{true},options);
        auto& image=views.front();
        if (image.pixels()) {
            const U type=image.channels==4?6:2;
            check(h.width==image.width && h.height==image.height && h.format==(8u|(type<<8)),
                  "GSC1 PNG header and raster disagree");
        } else {
            options.report(Phase::verifying);
            options.tracked(Backend::cpu,Phase::verifying,h.original,[&]{source::validateOriginal(h,image.data);});
            image.originalVerified=true;
        }
        return std::move(image);
    }
    // Opaque formats and TIFF need the original orientation, photometric
    // and alpha metadata. Let a native reader apply those in memory.
    return {original(input,options),0,0,0,0,true};
}

Inspection describe(const Frame& f,U length) {
    return {"FRAME","","",sizeof(Frame),length,f.size,f.payload,f.width,f.height,f.mode};
}

Inspection describe(const source::Header& h,U length) {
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
                      length,h.original,h.payload,h.width,h.height,h.method};
}

void describeRaster(ImageResult& result, const Frame& frame, U length, const Codec& codec) {
    result.mode=ImageMode::pixels;
    result.extension=".png";
    result.info=describe(frame,length);
    result.channels=frame.channels;
    result.backend=codec.backend();
#ifdef MICA_GSC_CPU
    if (const auto* stats=codec.cpuStatistics()) {
        result.fits=stats->fits;
        result.samples=stats->samples;
        result.nonzero=stats->nonzero;
    }
#endif
}

void publish(const fs::path& output, const Bytes& bytes, const ReadOptions& options) {
    options.report(Phase::writing,0,bytes.size());
    shfile::Stage stage(output);
    const auto path=stage.dir/"image";
    shfile::Output out(path,0644);
    options.tracked(Backend::cpu,Phase::writing,bytes.size(),[&]{
        for (size_t at=0; at<bytes.size();) {
            const size_t n=std::min(ioChunk,bytes.size()-at);
            out.write(bytes.data()+at,n);
            at+=n;
            options.report(Phase::writing,at,bytes.size());
        }
        out.finish();
    });
    options.report(Phase::publishing);
    stage.commit(path);
}

ImageResult restoreImage(const fs::path& path, const fs::path* output, const ReadOptions& options) {
    begin(options);
    Input input(path);
    check(input.length,"Missing GSC1 signature");
    ImageResult result;
    result.inputBytes=input.length;
    Bytes data;
    if (input.header) {
        result.info=describe(*input.header,input.length);
        result.extension=result.info.extension;
        data=original(input,options,&result);
    } else {
        check(input.frame.mode!=Frame::bytes,"Expected a GSC1 pixel stream");
        auto stream=input.load(options);
        options.report(output?Phase::decoding:Phase::verifying);
        Codec codec(options.backend,options.jobs);
        DeviceUsage usage(options,codec);
        options.tracked(codec.backend(),output?Phase::decoding:Phase::verifying,stream.size(),[&]{
            if (output) data=codec.decodePng(stream);
            else codec.verify(stream.data(),stream.size());
        });
        describeRaster(result,input.frame,input.length,codec);
    }
    options.report(Phase::verifying,1,1);
    if (output) {
        result.outputBytes=data.size();
        publish(*output,data,options);
    }
    return result;
}
} // namespace

std::optional<Inspection> tryInspect(const fs::path& path) {
    const Input input(path);
    if (!input.length) return {};
    return input.header ? describe(*input.header,input.length) : describe(input.frame,input.length);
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
    return runTask(TaskKind::readOriginal,options,[&](const ReadOptions& task) {
        begin(task);
        Input input(path);
        check(input.length,"Missing GSC1 signature");
        auto data=original(input,task);
        task.report(Phase::verifying,1,1);
        return data;
    });
}

Preview preview(const fs::path& path, const ReadOptions& options) {
    return runTask(TaskKind::previewImage,options,[&](const ReadOptions& task) {
        begin(task);
        Input input(path);
        check(input.length,"Missing GSC1 signature");
        auto image=render(input,task);
        task.report(image.originalVerified?Phase::verifying:Phase::decoding,1,1);
        return image;
    });
}

ImageResult unpackImage(const fs::path& input, const fs::path& output, const ReadOptions& options) {
    return runTask(TaskKind::decodeImage,options,[&](const ReadOptions& task) {
        return restoreImage(input,&output,task);
    });
}

ImageResult verifyImage(const fs::path& input, const ReadOptions& options) {
    return runTask(TaskKind::verifyImage,options,[&](const ReadOptions& task) {
        return restoreImage(input,nullptr,task);
    });
}

namespace {
ImageResult encodeImage(const fs::path& input, const fs::path& output, const ReadOptions& options,
                        ImageMode mode, bool fast) {
    begin(options);
    check(mode==ImageMode::original || mode==ImageMode::pixels,"Unknown GSC1 image mode");
    ImageResult result;
    Bytes stream;
    {
        // Keep the encoder and all of its scratch local to this operation.
        // Opaque sources and JER1 do not need to open a device.
        std::vector<Bytes> files;
        files.push_back(Input(input,true).load(options));
        const auto& file=files.front();
        result.inputBytes=file.size();
        options.report(Phase::encoding);
        if (mode==ImageMode::pixels) {
            check(file.size()>=8 && !std::memcmp(file.data(),"\211PNG\r\n\032\n",8),
                  "Pixels mode applies to PNG only");
            Codec codec(options.backend,options.jobs);
            DeviceUsage usage(options,codec);
            stream=options.tracked(codec.backend(),Phase::encoding,file.size(),[&]{
                return codec.encodePng(file,fast?Preset::fast:Preset::normal);
            });
            options.report(Phase::verifying);
            // Preserve the final whole-file check after pixel readback.
            const auto frame=Frame::readImageFile(stream.data(),stream.size());
            describeRaster(result,frame,U(stream.size()),codec);
        } else {
            // One digest per immutable input. Compare it against the final
            // envelope in addition to each encoder's exact readback.
            const auto digest=options.tracked(Backend::cpu,Phase::verifying,file.size(),[&]{
                shp::SHA hash;
                for (size_t at=0;at<file.size();at+=ioChunk) {
                    options.checkpoint();
                    hash.add(file.data()+at,std::min(ioChunk,file.size()-at));
                }
                return hash.end();
            });
            const auto tiffPlan=source::prepareTiff(file,&digest);
            if (!tiffPlan && image_source::detect(file.data(),file.size())!=image_source::unknown)
                stream=options.tracked(Backend::cpu,Phase::encoding,file.size(),[&]{
                    return source::encodeCommonImage(file,fast,digest);
                });
            if (stream.empty()) {
                options.checkpoint();
                Codec codec(options.backend,options.jobs);
                DeviceUsage usage(options,codec);
                result.backend=codec.backend();
                source::Session session(codec,fast);
                if (tiffPlan) {
                    auto frame=options.tracked(codec.backend(),Phase::encoding,file.size(),[&]{
                        return session.encodeTiff(file,*tiffPlan);
                    });
                    options.checkpoint();
                    stream=frame.empty()?source::storeTiffFallback(file,*tiffPlan)
                                        :source::finishTiffRecipe(*tiffPlan,frame);
                } else {
                    auto records=session.encode(files,options,&digest);
                    stream=std::move(records.front());
                }
            }
            // The encoders check their reversible transforms by readback.
            // Check the final envelope against the input, including storage
            // paths that skipped the transforms entirely.
            options.report(Phase::verifying);
            const auto h=source::Header::read(stream.data(),stream.size(),stream.size());
            check(h.original==file.size(),"GSC1 source length changed during encoding");
            check(digest==h.digest,"GSC1 source SHA-256 changed during encoding");
            if (h.method==source::raw) options.tracked(Backend::cpu,Phase::verifying,h.original,[&]{
                for (size_t at=0;at<file.size();at+=ioChunk) {
                    const size_t n=std::min(ioChunk,file.size()-at);
                    check(!std::memcmp(file.data()+at,stream.data()+source::headerBytes+at,n),
                          "GSC1 stored original changed");
                    options.checkpoint();
                }
            });
            result.info=describe(h,U(stream.size()));
            result.extension=result.info.extension;
        }
    }
    options.report(Phase::verifying,1,1);
    result.outputBytes=stream.size();
    publish(output,stream,options);
    return result;
}
} // namespace

ImageResult packImage(const fs::path& input, const fs::path& output, const ReadOptions& options,
                      ImageMode mode, bool fast) {
    return runTask(TaskKind::encodeImage,options,[&](const ReadOptions& task) {
        return encodeImage(input,output,task,mode,fast);
    });
}
} // namespace mica::gsc
