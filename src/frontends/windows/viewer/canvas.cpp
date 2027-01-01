#include "canvas.hpp"
#include <cmath>

namespace mica::win2 {
namespace {
void require(HRESULT result) {
    if(FAILED(result)) throw gsc::Error("Windows drawing service unavailable");
}
constexpr auto pixel=DXGI_FORMAT_B8G8R8A8_UNORM;
}

Canvas::Canvas(){
    require(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,factory.GetAddressOf()));
    require(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
                                reinterpret_cast<IUnknown**>(dwrite.GetAddressOf())));
    auto style=D2D1::StrokeStyleProperties();
    style.dashStyle=D2D1_DASH_STYLE_DASH;
    style.dashCap=D2D1_CAP_STYLE_ROUND;
    require(factory->CreateStrokeStyle(style,nullptr,0,&dash));
}
Canvas::~Canvas(){dropDC();}
void Canvas::dropDC(){
    if (previous) SelectObject(dc,previous);
    if (dib) DeleteObject(dib);
    if (dc) DeleteDC(dc);
    previous=nullptr;dib=nullptr;dc=nullptr;
}
void Canvas::begin(int w,int h,UINT dpi){
    if (!target) {
        auto props=D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                     D2D1::PixelFormat(pixel,D2D1_ALPHA_MODE_PREMULTIPLIED));
        require(factory->CreateDCRenderTarget(&props,&target));
        require(target->CreateSolidColorBrush(rgb(0),&solid));
    }
    if (!dc || w!=pxW || h!=pxH) {
        dropDC();
        BITMAPINFO bi{};
        bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth=w;
        bi.bmiHeader.biHeight=-h;
        bi.bmiHeader.biPlanes=1;
        bi.bmiHeader.biBitCount=32;
        dc=CreateCompatibleDC(nullptr);
        void* bits=nullptr;
        dib=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&bits,nullptr,0);
        if (!dc || !dib) {dropDC();throw gsc::Error("Cannot allocate window surface");}
        previous=SelectObject(dc,dib);
        pxW=w;pxH=h;
    }
    const RECT area{0,0,w,h};
    require(target->BindDC(dc,&area));
    factor=dpi/96.f;
    target->SetDpi(float(dpi),float(dpi));
    target->BeginDraw();
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    target->Clear(rgb(0,0));
}
void Canvas::finish(HDC destination){
    const auto hr=target->EndDraw();
    if(FAILED(hr)){
        releaseImage();
        solid.Reset();target.Reset();
        require(hr);
    }
    BitBlt(destination,0,0,pxW,pxH,dc,0,0,SRCCOPY);
}
ID2D1Brush* Canvas::brush(Color c){
    solid->SetColor(c);
    return solid.Get();
}
void Canvas::fill(Rect r,Color c,float radius){
    if (radius) target->FillRoundedRectangle(D2D1::RoundedRect(r,radius,radius),brush(c));
    else target->FillRectangle(r,brush(c));
}
void Canvas::stroke(Rect r,Color c,float radius,float weight,bool dashed){
    target->DrawRoundedRectangle(D2D1::RoundedRect(r,radius,radius),brush(c),weight,
                                 dashed?dash.Get():nullptr);
}
void Canvas::gradient(Rect r,Color top,Color bottom,float radius){
    D2D1_GRADIENT_STOP points[]={{0,top},{1,bottom}};
    ComPtr<ID2D1GradientStopCollection> stops;
    ComPtr<ID2D1LinearGradientBrush> paint;
    if (FAILED(target->CreateGradientStopCollection(points,2,&stops)) ||
        FAILED(target->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(
            {r.left,r.top},{r.left,r.bottom}),stops.Get(),&paint))) {
        fill(r,top,radius);return;
    }
    target->FillRoundedRectangle(D2D1::RoundedRect(r,radius,radius),paint.Get());
}
void Canvas::line(float x,float y,float xx,float yy,Color c){
    float unit=1/factor;
    if(x==xx) x=xx=(std::floor(x*factor)+.5f)*unit;
    if(y==yy) y=yy=(std::floor(y*factor)+.5f)*unit;
    target->DrawLine({x,y},{xx,yy},brush(c),unit);
}
void Canvas::text(const Text& label,Rect r,float size,Color c,bool bold,Align align){
    if (label.empty() || width(r)<2 || height(r)<2) return;
    bool chinese=std::any_of(label.begin(),label.end(),[](wchar_t c){return c>=0x3000;});
    int key=int(size*10)*20+int(align)*4+int(chinese)*2+bold;
    auto& font=fonts[key];
    if (!font) {
        require(dwrite->CreateTextFormat(chinese?L"Microsoft YaHei UI":L"Segoe UI",nullptr,bold?DWRITE_FONT_WEIGHT_SEMI_BOLD:DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,size,L"zh-CN",&font));
        font->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        font->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        font->SetTextAlignment(align==Align::left?DWRITE_TEXT_ALIGNMENT_LEADING:
                align==Align::right?DWRITE_TEXT_ALIGNMENT_TRAILING:DWRITE_TEXT_ALIGNMENT_CENTER);
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER,0,0};
        ComPtr<IDWriteInlineObject> dots;
        if(SUCCEEDED(dwrite->CreateEllipsisTrimmingSign(font.Get(),&dots))) font->SetTrimming(&trim,dots.Get());
    }
    target->DrawText(label.data(),UINT32(label.size()),font.Get(),r,brush(c),D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

// Tile uploads so a long panorama does not exceed D2D's per-bitmap dimension limit.
void Canvas::picture(const Surface& s,Rect bounds,bool nearest){
    if (!s.width || !s.height) return;
    if (tiles.empty()) {
        const UINT limit=std::min<UINT>(target->GetMaximumBitmapSize(),4096);
        gsc::check(limit!=0,"No bitmap capacity");
        const auto props=D2D1::BitmapProperties(D2D1::PixelFormat(pixel,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
        std::vector<Tile> pending;
        for (UINT y=0;y<s.height;y+=limit) for(UINT x=0;x<s.width;x+=limit) {
            const UINT w=std::min(limit,s.width-x),h=std::min(limit,s.height-y);
            Tile part;
            part.source=box(float(x),float(y),float(w),float(h));
            require(target->CreateBitmap({w,h},s.bgra.data()+size_t(y)*s.stride+4*x,s.stride,
                                         props,&part.bitmap));
            pending.push_back(std::move(part));
        }
        tiles=std::move(pending);
    }
    const float sx=width(bounds)/s.width,sy=height(bounds)/s.height;
    for(const auto& part:tiles) {
        const auto r=part.source;
        const Rect area{bounds.left+sx*r.left,bounds.top+sy*r.top,bounds.left+sx*r.right,bounds.top+sy*r.bottom};
        target->DrawBitmap(part.bitmap.Get(),area,1,nearest?D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR:
                           D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }
}
} // namespace mica::win2
