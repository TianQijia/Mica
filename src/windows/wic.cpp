// The portable reader has already handled PNG, JPEG, WebP, JPEG XL and
// ordinary BMPs. Only the system-format fallback needs COM.
#include "../archive/system_image.hpp"
#include <cstring>
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

namespace shp::system_image {
namespace {
using Microsoft::WRL::ComPtr;

struct Apartment {
    HRESULT status=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ~Apartment(){if(SUCCEEDED(status))CoUninitialize();}
};

#ifndef __IWICBitmapSourceTransform_INTERFACE_DEFINED__
// The LLVM-MinGW wincodec.h used by the Windows build omits this Windows
// SDK interface. Use the same COM ABI, including stdcall on 32-bit Windows.
constexpr IID IID_IWICBitmapSourceTransform={
    0x3b16811b,0x6a43,0x4ec9,{0xb7,0x13,0x3d,0x5a,0x0c,0x13,0xb9,0x40}};
struct IWICBitmapSourceTransform : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CopyPixels(const WICRect*,UINT,UINT,WICPixelFormatGUID*,
                                                 WICBitmapTransformOptions,UINT,UINT,BYTE*)=0;
    virtual HRESULT STDMETHODCALLTYPE GetClosestSize(UINT*,UINT*)=0;
    virtual HRESULT STDMETHODCALLTYPE GetClosestPixelFormat(WICPixelFormatGUID*)=0;
    virtual HRESULT STDMETHODCALLTYPE DoesSupportTransform(WICBitmapTransformOptions,BOOL*)=0;
};
#endif

void readAlpha(IWICBitmapFrameDecode* frame,Raster& im) {
    // HEIF/AVIF can still expose 32bppBGR when an auxiliary item carries
    // alpha. Request the native alpha plane from the same decoder frame.
    // WICConvertBitmapSource would synthesize 255 for all those pixels.
    constexpr const char* unavailable="Windows 无法完整读取 HEIF / AVIF 透明通道，请保留原件";
    ComPtr<IWICBitmapSourceTransform> transform;
    require(frame->QueryInterface(IID_IWICBitmapSourceTransform,
            reinterpret_cast<void**>(transform.GetAddressOf()))==S_OK && transform,unavailable);
    WICPixelFormatGUID format=GUID_WICPixelFormat8bppAlpha;
    require(transform->GetClosestPixelFormat(&format)==S_OK &&
            IsEqualGUID(format,GUID_WICPixelFormat8bppAlpha),unavailable);
    Bytes alpha(size_t(im.w)*im.h);
    require(transform->CopyPixels(nullptr,im.w,im.h,&format,WICBitmapTransformRotate0,
            im.w,UINT(alpha.size()),alpha.data())==S_OK &&
            IsEqualGUID(format,GUID_WICPixelFormat8bppAlpha),unavailable);
    // Leave each unassociated color sample untouched, even for alpha=0.
    for(size_t i=0;i<alpha.size();++i)im.rgba[4*i+3]=alpha[i];
}

// Check the original format before accepting an 8-bit WIC conversion. In
// particular, do not un-premultiply a frame to invent missing RGB samples.
bool supported(REFGUID guid) {
    for(const GUID* format:{
        &GUID_WICPixelFormat1bppIndexed, &GUID_WICPixelFormat2bppIndexed,
        &GUID_WICPixelFormat4bppIndexed, &GUID_WICPixelFormat8bppIndexed,
        &GUID_WICPixelFormatBlackWhite, &GUID_WICPixelFormat2bppGray,
        &GUID_WICPixelFormat4bppGray, &GUID_WICPixelFormat8bppGray,
        &GUID_WICPixelFormat16bppBGR555, &GUID_WICPixelFormat16bppBGR565,
        &GUID_WICPixelFormat16bppBGRA5551, &GUID_WICPixelFormat24bppBGR,
        &GUID_WICPixelFormat24bppRGB, &GUID_WICPixelFormat32bppBGR,
        &GUID_WICPixelFormat32bppRGB, &GUID_WICPixelFormat32bppBGRA,
        &GUID_WICPixelFormat32bppRGBA})
        if(IsEqualGUID(guid,*format))return true;
    return false;
}
bool hasStraight8BitAlpha(REFGUID guid) {
    // BGRA5551 only has one alpha bit. It cannot replace the original
    // eight-bit plane declared by a HEIF or AVIF container.
    return IsEqualGUID(guid,GUID_WICPixelFormat32bppBGRA) ||
           IsEqualGUID(guid,GUID_WICPixelFormat32bppRGBA);
}
}

void decode(const Bytes& file,Raster& im) {
    Apartment apartment;
    // A GUI caller can already be running in a single-threaded apartment.
    require(SUCCEEDED(apartment.status)||apartment.status==RPC_E_CHANGED_MODE,
            "无法初始化 Windows 图像组件");
    ComPtr<IWICImagingFactory> factory;
    require(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&factory))));
    ComPtr<IWICStream> stream;
    require(SUCCEEDED(factory->CreateStream(&stream)));
    // WIC has no const input overload. The read-only decoder and stream
    // stay inside this scope and never retain the caller's buffer.
    require(SUCCEEDED(stream->InitializeFromMemory(const_cast<BYTE*>(file.data()),DWORD(file.size()))));
    ComPtr<IWICBitmapDecoder> decoder;
    const bool heif=std::memcmp(file.data()+4,"ftyp",4)==0;
    const char* unreadable=heif ?
        "Windows 无法解码此 HEIF / AVIF，请检查图像特性及 HEIF / AV1 / HEVC 扩展，或保留原件" : damaged;
    require(SUCCEEDED(factory->CreateDecoderFromStream(stream.Get(),nullptr,
            WICDecodeMetadataCacheOnDemand,&decoder)),unreadable);
    UINT count=0,w=0,h=0;
    require(SUCCEEDED(decoder->GetFrameCount(&count)),unreadable);
    require(count==1,multi);
    ComPtr<IWICBitmapFrameDecode> frame;
    require(SUCCEEDED(decoder->GetFrame(0,&frame))&&SUCCEEDED(frame->GetSize(&w,&h)),unreadable);
    WICPixelFormatGUID format{};
    require(SUCCEEDED(frame->GetPixelFormat(&format)),unreadable);
    require(supported(format),"不支持高位深、浮点、预乘透明度或此色彩格式");
    im.allocate(w,h);
    ComPtr<IWICBitmapSource> rgba;
    require(SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppRGBA,frame.Get(),&rgba)),unreadable);
    require(SUCCEEDED(rgba->CopyPixels(nullptr,w*4,UINT(im.rgba.size()),im.rgba.data())),unreadable);
    // Some codecs already return straight RGBA8. Others need the
    // independent 8bppAlpha transform to retain the entire plane.
    if(im.hasStraightAlpha && !hasStraight8BitAlpha(format))readAlpha(frame.Get(),im);
}
} // namespace shp::system_image
