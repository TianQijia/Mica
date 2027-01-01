#include "surface.hpp"
#include "png_metadata.hpp"
#include <fstream>
#include <iostream>
#include <wincodec.h>
#include <wrl/client.h>

namespace {
namespace fs=std::filesystem;
using namespace mica::win2;
using namespace mica::gsc;
using Microsoft::WRL::ComPtr;
struct Apartment {
    Apartment() { check(SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED)),"COM initialization"); }
    ~Apartment() { CoUninitialize(); }
};

void ok(HRESULT status) {
    if (FAILED(status)) throw Error("WIC test fixture failed: "+std::to_string(status));
}
template<class Exception=Error, class Fn> void reject(Fn fn) {
    try { fn(); } catch (const Exception&) { return; }
    throw Error("Operation unexpectedly succeeded");
}

Bytes encode(REFGUID container, UINT w, UINT h, const Bytes& bgr, UINT channels) {
    ComPtr<IWICImagingFactory> factory;
    ok(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)));
    ComPtr<IStream> stream;
    ok(CreateStreamOnHGlobal(nullptr,TRUE,&stream));
    ComPtr<IWICBitmapEncoder> encoder;
    ok(factory->CreateEncoder(container,nullptr,&encoder));
    ok(encoder->Initialize(stream.Get(),WICBitmapEncoderNoCache));
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> properties;
    ok(encoder->CreateNewFrame(&frame,&properties));
    ok(frame->Initialize(properties.Get()));
    ok(frame->SetSize(w,h));
    const auto expected=channels==4?GUID_WICPixelFormat32bppBGRA:GUID_WICPixelFormat24bppBGR;
    auto format=expected;
    ok(frame->SetPixelFormat(&format));
    check(IsEqualGUID(format,expected),"Unexpected encoder format");
    check(bgr.size()==w*h*channels,"Test input length");
    ok(frame->WritePixels(h,w*channels,UINT(bgr.size()),const_cast<Byte*>(bgr.data())));
    ok(frame->Commit());
    ok(encoder->Commit());
    STATSTG info{};
    ok(stream->Stat(&info,STATFLAG_NONAME));
    ok(stream->Seek({},STREAM_SEEK_SET,nullptr));
    Bytes bytes(static_cast<size_t>(info.cbSize.QuadPart));
    ULONG got=0;
    ok(stream->Read(bytes.data(),ULONG(bytes.size()),&got));
    check(got==bytes.size(),"Short image");
    return bytes;
}

Bytes exif(const Bytes& jpeg,Byte tag) {
    check(jpeg.size()>4&&jpeg[0]==255&&jpeg[1]==216,"JPEG SOI");
    Bytes result{255,216,255,225,0,34,'E','x','i','f',0,0,'I','I',42,0,8,0,0,0,1,0,
                 0x12,1,3,0,1,0,0,0,tag,0,0,0,0,0,0,0};
    result.insert(result.end(),jpeg.begin()+2,jpeg.end());
    return result;
}

Bytes pngChunk(Bytes png,Bytes chunk) {
    check(png.size()>=33 && chunk.size()>=8 && pngmeta::big(chunk.data())==chunk.size()-8,
          "Invalid PNG test fixture");
    const UINT crc=pngmeta::crc(chunk.data()+4,chunk.size()-4);
    for (UINT shift:{24,16,8,0}) chunk.push_back(Byte(crc>>shift));
    png.insert(png.begin()+33,chunk.begin(),chunk.end());
    return png;
}

// Generate all test images in memory. Only the decodeFile tests write
// fixtures, in a directory private to this invocation.
class Fixtures {
    fs::path dir;
    std::vector<fs::path> files;
public:
    Fixtures() {
        GUID guid{};
        ok(CoCreateGuid(&guid));
        WCHAR id[40]{};
        check(StringFromGUID2(guid,id,40)>0,"Fixture directory name");
        dir=fs::current_path()/(std::wstring(L"surface-")+id);
        check(fs::create_directory(dir),"Fixture directory creation failed");
    }
    Fixtures(const Fixtures&)=delete;
    Fixtures& operator=(const Fixtures&)=delete;
    ~Fixtures() {
        std::error_code ec;
        for (const auto& file:files) fs::remove(file,ec);
        fs::remove(dir,ec);
    }
    fs::path save(const fs::path& name,const Bytes& bytes) {
        auto file=dir/name;
        files.push_back(file);
        std::ofstream output(file,std::ios::binary);
        output.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
        output.close();
        check(bool(output),"Fixture write failed");
        return file;
    }
    void checkContents() const {
        for (const auto& entry:fs::directory_iterator(dir)) {
            check(std::find(files.begin(),files.end(),entry.path())!=files.end(),
                  "Unexpected temporary preview file");
        }
    }
};
Surface decode(const Bytes& encoded,const ReadOptions& options={}) {
    Preview file{encoded,0,0,0,0,true};
    auto image=decodePreview(std::move(file),options);
    check(file.data.empty() && !file.originalVerified,"Input retained after decode");
    check(image.stride==image.width*4 && image.bgra.size()==size_t(image.stride)*image.height,
          "Incorrect surface stride");
    return image;
}
void run() {
    Fixtures fixtures;
    constexpr UINT w=67,h=37;
    Bytes bgr,expected;
    for(UINT y=0;y<h;++y) for(UINT x=0;x<w;++x) {
        const Byte b=Byte(x*3),g=Byte(y*6),r=Byte(x^y);
        bgr.insert(bgr.end(),{b,g,r});
        expected.insert(expected.end(),{b,g,r,255});
    }
    for (const auto& type:{GUID_ContainerFormatBmp,GUID_ContainerFormatTiff}) {
        const auto bytes=encode(type,w,h,bgr,3);
        const auto name=IsEqualGUID(type,GUID_ContainerFormatBmp)?"fixture.bmp":"fixture.tiff";
        const auto path=fixtures.save(name,bytes);
        auto image=decode(bytes);
        check(image.width==w && image.height==h && image.bgra==expected,"Incorrect 24bpp pixels");
        check(decodeFile(path,{}).bgra==image.bgra,"Disk/memory mismatch");
        std::cout<<"PASS "<<name<<" BGR24 exact, filename and memory\n";
    }
    const Bytes bgra{11,91,207,0,255,0,0,128,0,255,0,255,0,0,255,16};
    const auto png=encode(GUID_ContainerFormatPng,2,2,bgra,4);
    const Bytes premultiplied{0,0,0,0,128,0,0,128,0,255,0,255,0,0,16,16};
    const auto pngPath=fixtures.save(fs::u8path(u8"图像-α.png"),png);
    check(decodeFile(pngPath,{}).bgra==premultiplied && decode(png).bgra==premultiplied,
          "WIC PNG premultiplication");
    const Bytes straight{207,91,11,0,0,0,255,128,0,255,0,255,255,0,0,16};
    check(decodePreview({straight,2,2,4,8,false},{}).bgra==premultiplied,"RGBA conversion");
    check(decodePreview({{10,20,30,111,40,50,60,23},1,2,3,4,false},{}).bgra==
          Bytes{30,20,10,255,60,50,40,255},"Padded RGB conversion");
    check(decodePreview({{99,117,132,131},1,1,4,4,false},{}).bgra==Bytes{68,60,51,131},
          "Straight alpha rounding");
    auto keyed=pngChunk(encode(GUID_ContainerFormatPng,2,1,{60,40,20,61,40,20},3),
                        {0,0,0,6,'t','R','N','S',0,20,0,40,0,60});
    check(decode(keyed).bgra==Bytes{0,0,0,0,61,40,20,255},"PNG truecolour tRNS");
    std::cout<<"PASS PNG Unicode path, direct RGBA8, padded RGB8, premultiplied alpha\n";

    const auto jpeg=encode(GUID_ContainerFormatJpeg,w,h,bgr,3);
    const auto plain=decode(jpeg);
    for (Byte tag=1;tag<=8;++tag) {
        auto rotated=exif(jpeg,tag);
        auto image=decode(rotated);
        if (tag==6) {
            const auto path=fixtures.save("orientation6.jpg",rotated);
            check(decodeFile(path,{}).bgra==image.bgra,"Disk JPEG orientation");
        }
        check(image.width==(tag>=5?h:w) && image.height==(tag>=5?w:h),"Incorrect EXIF dimensions");
        for (UINT y=0;y<image.height;++y) for (UINT x=0;x<image.width;++x) {
            const UINT sx[]={x,w-1-x,w-1-x,x,y,y,w-1-y,w-1-y};
            const UINT sy[]={y,y,h-1-y,h-1-y,x,h-1-x,h-1-x,x};
            const auto p=plain.bgra.data()+sy[tag-1]*plain.stride+sx[tag-1]*4;
            check(!std::memcmp(p,image.bgra.data()+image.stride*y+4*x,4),"Wrong EXIF pixel");
        }
    }
    std::cout<<"PASS JPEG EXIF orientations 1..8 all pixels, 6 (90 CW) file and memory\n";
    Bytes chunk{0,0,0,26,'e','X','I','f','M','M',0,42,0,0,0,8,0,1,1,0x12,0,3,0,0,0,1,0,6,0,0,0,0,0,0};
    auto rotatedPng=pngChunk(png,chunk);
    check(decode(rotatedPng).bgra==Bytes{0,255,0,255,0,0,0,0,0,0,16,16,128,0,0,128},
          "PNG EXIF orientation");
    chunk[15]=255; // IFD points past the chunk despite the valid CRC.
    reject([&]{decode(pngChunk(png,chunk));});
    rotatedPng[33+chunk.size()]^=1;
    reject([&]{decode(rotatedPng);});
    std::cout<<"PASS PNG eXIf orientation 6 and alpha\n";
    constexpr UINT largeW=1025,largeH=300;
    Bytes large(largeW*largeH*4);
    for (UINT i=0;i<largeW*largeH;++i) {
        large[i*4]=Byte(i); large[i*4+1]=Byte(i/largeW); large[i*4+3]=255;
    }
    const auto multiband=encode(GUID_ContainerFormatPng,largeW,largeH,large,4);
    check(decode(multiband).bgra==large,"Incorrect multi-band copy");
    std::cout<<"PASS multi-band PNG 1025x300\n";
    reject([&]{decode({1,2,3,4});});
    reject([&]{decode(Bytes(png.begin(),png.begin()+16));});
    reject([&]{decode(exif(jpeg,9));});
    reject([&]{decodePreview({png,0,0,0,0,false},{});});
    reject([&]{decodePreview({{0,0,0},UINT32_MAX,2,3,3,false},{});});
    reject([&]{decodePreview({{1,2,3},2,2,3,3,false},{});});
    std::cout<<"PASS damaged image, invalid EXIF, unverified source and invalid layouts rejected\n";
    ReadOptions budget;
    budget.maxBytes=png.size()+2*2*8;
    check(decode(png,budget).bgra==premultiplied,"WIC budget boundary");
    --budget.maxBytes;
    reject<BudgetError>([&]{decode(png,budget);});
    reject<BudgetError>([&]{decodeFile(pngPath,budget);});
    budget.maxBytes=straight.size()+2*2*8;
    check(decodePreview({straight,2,2,4,8,false},budget).bgra==premultiplied,"RGB budget boundary");
    --budget.maxBytes;
    reject<BudgetError>([&]{decodePreview({straight,2,2,4,8,false},budget);});
    budget.maxBytes=png.size()-1;
    reject<BudgetError>([&]{decodeFile(pngPath,budget);});
    std::cout<<"PASS input + decoded + display budgets and exact boundaries\n";
    ReadOptions cancel;
    cancel.cancelled=[] {return true;};
    reject<Cancelled>([&]{decodeFile(pngPath,cancel);});
    reject<Cancelled>([&]{decode(png,cancel);});
    unsigned polls=0;
    cancel.cancelled=[&] {return ++polls>=7;};
    reject<Cancelled>([&]{decode(png,cancel);});
    polls=0;
    cancel.cancelled=[&] {return ++polls>=4;};
    reject<Cancelled>([&]{decodePreview({straight,2,2,4,8,false},cancel);});
    std::cout<<"PASS early and in-flight cancellation\n";
    fixtures.checkContents();
}
}
int main() {
    try {
        Apartment worker;
        run();
    } catch (const std::exception& e) {
        std::cerr<<"FAIL "<<e.what()<<'\n';
        return 1;
    }
}
