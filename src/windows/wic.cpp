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
}

void decode(const Bytes& file,Raster& im) {
    // The HEIF extension can report a single 32bppBGR frame even when an
    // auxiliary item carries alpha. Converting that frame to RGBA silently
    // replaces the entire alpha plane with 255.
    require(!im.hasAuxiliaryImage,"Windows 无法无损读取含透明通道或附加影像的 HEIF / AVIF，请保留原件");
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
    require(SUCCEEDED(factory->CreateDecoderFromStream(stream.Get(),nullptr,
            WICDecodeMetadataCacheOnDemand,&decoder)),heif?
            "Windows 无法读取该图片。请检查文件或安装对应的 HEIF / AV1 / HEVC 图像扩展。":damaged);
    UINT count=0,w=0,h=0;
    require(SUCCEEDED(decoder->GetFrameCount(&count))&&count==1,multi);
    ComPtr<IWICBitmapFrameDecode> frame;
    require(SUCCEEDED(decoder->GetFrame(0,&frame))&&SUCCEEDED(frame->GetSize(&w,&h)));
    WICPixelFormatGUID format{};
    require(SUCCEEDED(frame->GetPixelFormat(&format)));
    require(supported(format),"不支持高位深、浮点、预乘透明度或此色彩格式");
    im.allocate(w,h);
    ComPtr<IWICBitmapSource> rgba;
    require(SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppRGBA,frame.Get(),&rgba)));
    require(SUCCEEDED(rgba->CopyPixels(nullptr,w*4,UINT(im.rgba.size()),im.rgba.data())));
}
} // namespace shp::system_image
