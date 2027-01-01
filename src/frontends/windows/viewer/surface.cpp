#include "surface.hpp"
#include "png_metadata.hpp"
#include "../../../engine/common/file_io.hpp"
#include "../../../engine/common/image_limits.hpp"
#include <wincodec.h>
#include <wrl/client.h>

namespace mica::win2 {
namespace {
using Microsoft::WRL::ComPtr;
using gsc::Byte;
using gsc::Bytes;
using gsc::ReadOptions;
using gsc::Wide;
using gsc::check;

void require(HRESULT status, const char* what) {
    if (FAILED(status)) throw gsc::Error(what);
}

// The common limits also keep every 32-bit WIC stride/rectangle in range.
// Reserve at least one decoded BGRA plane and one display copy. WIC may
// expose a deeper native source, in which case charge its full row pitch.
void budget(const ReadOptions& options, size_t input, UINT w, UINT h, UINT bits=32) {
    options.checkpoint();
    check(shlimit::dimensions(w,h),"Invalid or oversized preview dimensions");
    check(bits>0 && bits<=256,"Unsupported WIC pixel format");
    const Wide display=Wide(w)*4*h;
    const Wide decoded=((Wide(w)*std::max<UINT>(bits,32)+31)/32)*4*h;
    check(display<=UINT32_MAX,"Preview exceeds WIC buffer limits");
    options.requireBytes(input);
    if (decoded+display>options.maxBytes-input)
        throw gsc::BudgetError("Preview exceeds input, decoded and display budget");
}

Surface allocate(UINT w, UINT h) {
    return {w,h,w*4,Bytes(size_t(w)*4*h)};
}

Surface pixels(const gsc::Preview& p, const ReadOptions& options) {
    budget(options,p.data.size(),p.width,p.height);
    check((p.channels==3 || p.channels==4) && p.stride>=p.width*p.channels &&
          Wide(p.stride)*p.height==p.data.size(),"Invalid RGB preview layout");
    auto result=allocate(p.width,p.height);
    for (UINT y=0;y<p.height;++y) {
        if (!(y%32)) options.checkpoint();
        const auto* src=p.data.data()+size_t(y)*p.stride;
        auto* out=result.bgra.data()+size_t(y)*result.stride;
        for (UINT x=0;x<p.width;++x,src+=p.channels,out+=4) {
            const UINT a=p.channels==4?src[3]:255;
            out[0]=Byte((src[2]*a+127)/255);
            out[1]=Byte((src[1]*a+127)/255);
            out[2]=Byte((src[0]*a+127)/255);
            out[3]=Byte(a);
        }
    }
    options.checkpoint();
    return result;
}

struct Property {
    PROPVARIANT value{};
    ~Property() { PropVariantClear(&value); }
};

// Windows PNG decoders do not consistently expose eXIf through the WIC
// query reader. Inspect just the primary IFD in that bounded chunk. Pixel
// and alpha decoding still goes through the same native WIC stream.
UINT pngOrientation(const Bytes& bytes, const ReadOptions& options) {
    namespace meta=gsc::pngmeta;
    for (size_t pos=8;pos<bytes.size();) {
        options.checkpoint();
        const auto* p=bytes.data()+pos;
        const size_t chunk=meta::chunkSize(p,bytes.size()-pos);
        if (meta::tag(p+4,"IEND")) break;
        pos+=chunk;
        if (!meta::tag(p+4,"eXIf")) continue;
        const size_t n=chunk-12;
        check(n>=8 && meta::crc(p+4,n+4)==meta::big(p+8+n),"Invalid PNG EXIF chunk");
        const auto* tiff=p+8;
        const bool be=tiff[0]=='M';
        check((be || tiff[0]=='I') && tiff[0]==tiff[1],"Invalid PNG EXIF byte order");
        auto word=[be](const Byte* q)->UINT { return be?UINT(q[0])<<8|q[1]:UINT(q[1])<<8|q[0]; };
        const auto number=be?meta::big:meta::little;
        const size_t offset=number(tiff+4);
        check(word(tiff+2)==42 && offset>=8 && offset<=n-2,"Invalid PNG EXIF offset");
        const UINT count=word(tiff+offset);
        check(count<=(n-offset-2)/12,"Truncated PNG EXIF directory");
        for (UINT i=0;i<count;++i) {
            const auto* e=tiff+offset+2+i*12;
            if (word(e)!=274) continue;
            const UINT tag=word(e+8);
            check(word(e+2)==3 && number(e+4)==1 && tag>=1 && tag<=8,
                  "Invalid PNG EXIF orientation");
            return tag;
        }
        break;
    }
    return 1;
}

// WIC exposes the primary IFD below APP1 for JPEG and at the TIFF root.
// A missing tag means unrotated. Invalid metadata must not silently change
// the image's orientation.
UINT orientation(IWICBitmapFrameDecode* frame, REFGUID container) {
    const bool jpeg=IsEqualGUID(container,GUID_ContainerFormatJpeg);
    if (!jpeg && !IsEqualGUID(container,GUID_ContainerFormatTiff)) return 1;
    ComPtr<IWICMetadataQueryReader> reader;
    HRESULT hr=frame->GetMetadataQueryReader(&reader);
    if (hr==WINCODEC_ERR_UNSUPPORTEDOPERATION) return 1;
    require(hr,"Unable to read image metadata");
    Property property;
    hr=reader->GetMetadataByName(jpeg?L"/app1/ifd/{ushort=274}":L"/ifd/{ushort=274}",
                                 &property.value);
    if (hr==WINCODEC_ERR_PROPERTYNOTFOUND || hr==WINCODEC_ERR_PROPERTYNOTSUPPORTED) return 1;
    require(hr,"Unable to read EXIF orientation");
    const auto& v=property.value;
    const UINT tag=v.vt==VT_UI2?v.uiVal:v.vt==VT_UI4?v.ulVal:0;
    check(tag>=1 && tag<=8,"Invalid EXIF orientation");
    return tag;
}

UINT bitDepth(IWICImagingFactory* factory,IWICBitmapFrameDecode* frame) {
    GUID native{};
    require(frame->GetPixelFormat(&native),"Unable to query pixel format");
    ComPtr<IWICComponentInfo> component;
    require(factory->CreateComponentInfo(native,&component),"Unknown WIC pixel format");
    ComPtr<IWICPixelFormatInfo> format;
    require(component.As(&format),"Missing WIC pixel description");
    UINT bits=0;
    require(format->GetBitsPerPixel(&bits),"Missing WIC pixel depth");
    return bits;
}

// Transform top-down source coordinates to display coordinates. Orientations
// 5..8 transpose the axes. Copy a band at a time so there is no extra
// full-size rotation allocation or repeated bottom-up JPEG seeking.
Surface copy(IWICBitmapSource* source, UINT w, UINT h, UINT tag, const ReadOptions& options) {
    const bool swap=tag>=5;
    const bool flipX=tag==2 || tag==3 || tag==6 || tag==7;
    const bool flipY=tag==3 || tag==4 || tag==7 || tag==8;
    auto result=swap?allocate(h,w):allocate(w,h);
    const UINT stride=w*4;
    const UINT rows=std::min<UINT>(h,std::max<UINT>(1,(1u<<20)/stride));
    Bytes scratch(tag==1?0:stride*rows);
    for (UINT top=0;top<h;top+=rows) {
        options.checkpoint();
        const UINT count=std::min(rows,h-top);
        WICRect rect{0,INT(top),INT(w),INT(count)};
        auto* band=tag==1?result.bgra.data()+size_t(top)*stride:scratch.data();
        require(source->CopyPixels(&rect,stride,stride*count,band),"Cannot decode image pixels");
        if (tag==1) continue;
        for (UINT y=top;y<top+count;++y) {
            const auto* src=band+(y-top)*stride;
            for (UINT x=0;x<w;++x,src+=4) {
                const UINT u=swap?y:x, v=swap?x:y;
                const UINT dx=flipX?result.width-1-u:u, dy=flipY?result.height-1-v:v;
                std::memcpy(result.bgra.data()+size_t(dy)*result.stride+dx*4,src,4);
            }
        }
    }
    options.checkpoint();
    return result;
}

// InitializeFromMemory borrows its backing bytes. This by-value parameter
// owns them until every COM reference (including the converter) is gone.
Surface nativeImage(Bytes bytes, const ReadOptions& options) {
    options.checkpoint();
    check(!bytes.empty() && bytes.size()<=UINT32_MAX,"Invalid WIC input size");
    options.requireBytes(bytes.size()+Wide(8));
    ComPtr<IWICImagingFactory> factory;
    require(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,
                             IID_PPV_ARGS(&factory)),"Windows Imaging Component unavailable");
    ComPtr<IWICStream> stream;
    require(factory->CreateStream(&stream),"Cannot create a memory stream");
    require(stream->InitializeFromMemory(bytes.data(),DWORD(bytes.size())),"Cannot load image stream");
    ComPtr<IWICBitmapDecoder> decoder;
    require(factory->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnDemand,
                                             &decoder),"Damaged or unsupported image");
    options.checkpoint();
    ComPtr<IWICBitmapFrameDecode> frame;
    require(decoder->GetFrame(0,&frame),"Missing image frame");
    UINT w=0,h=0;
    require(frame->GetSize(&w,&h),"Invalid image size");
    budget(options,bytes.size(),w,h,bitDepth(factory.Get(),frame.Get()));
    GUID container{};
    require(decoder->GetContainerFormat(&container),"Unknown image container");
    const UINT tag=IsEqualGUID(container,GUID_ContainerFormatPng)
                   ?pngOrientation(bytes,options):orientation(frame.Get(),container);
    options.checkpoint();
    ComPtr<IWICBitmapSource> converted;
    require(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA,frame.Get(),&converted),
            "Unable to convert image to premultiplied BGRA");
    options.checkpoint();
    return copy(converted.Get(),w,h,tag,options);
}

struct CloseFile {
    void operator()(HANDLE handle) const noexcept { CloseHandle(handle); }
};
Bytes readFile(const std::filesystem::path& path, const ReadOptions& options) {
    options.checkpoint();
    const auto name=shfile::inputPath(path);
    HANDLE handle=CreateFileW(name.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                              FILE_FLAG_SEQUENTIAL_SCAN|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    check(handle!=INVALID_HANDLE_VALUE,"Cannot open preview input");
    std::unique_ptr<void,CloseFile> file(handle);
    LARGE_INTEGER length{};
    check(GetFileType(handle)==FILE_TYPE_DISK && GetFileSizeEx(handle,&length) &&
          length.QuadPart>0 && length.QuadPart<=UINT32_MAX,"Invalid image input length");
    options.requireBytes(Wide(length.QuadPart)+8);
    options.checkpoint();
    Bytes bytes(size_t(length.QuadPart));
    for (size_t at=0;at<bytes.size();) {
        const DWORD n=DWORD(std::min<size_t>(1u<<20,bytes.size()-at));
        DWORD done=0;
        check(ReadFile(handle,bytes.data()+at,n,&done,nullptr) && done==n,"Truncated image input");
        at+=done;
        options.checkpoint();
    }
    return bytes;
}
} // namespace

Surface decodePreview(gsc::Preview&& input, const gsc::ReadOptions& options) {
    gsc::Preview owned=std::move(input);
    input.release();
    options.checkpoint();
    if (owned.pixels()) return pixels(owned,options);
    check(owned.originalVerified,"Image preview needs a verified original");
    return nativeImage(std::move(owned.data),options);
}

Surface decodeFile(const std::filesystem::path& path, const gsc::ReadOptions& options) {
    return nativeImage(readFile(path,options),options);
}
} // namespace mica::win2
