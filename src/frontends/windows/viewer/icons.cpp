#include "icons.hpp"
#include <wrl/client.h>
#include <initializer_list>

namespace mica::win2 {
namespace {
using Microsoft::WRL::ComPtr;
using Geometry = ComPtr<ID2D1PathGeometry>;
using Point = D2D1_POINT_2F;

// Outlines use a 24 DIP coordinate system. Curved segments include the
// quadratic control point after the destination.
struct Edge { float x,y,cx=-1,cy=-1; };
Geometry path(ID2D1Factory* factory, Point start, std::initializer_list<Edge> edges, bool close=true) {
    Geometry geometry;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(&geometry)) || FAILED(geometry->Open(&sink))) return {};
    sink->BeginFigure(start,close?D2D1_FIGURE_BEGIN_FILLED:D2D1_FIGURE_BEGIN_HOLLOW);
    for (auto e:edges) {
        if (e.cx<0) sink->AddLine({e.x,e.y});
        else sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment({e.cx,e.cy},{e.x,e.y}));
    }
    sink->EndFigure(close?D2D1_FIGURE_END_CLOSED:D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close())) return {};
    return geometry;
}

// Reuse only factory resources. No brush, window, bitmap or render target
// survives a draw, including a device reset during a DPI transition.
struct Shapes {
    ComPtr<ID2D1Factory> factory;
    ComPtr<ID2D1StrokeStyle> round;
    Geometry page,fold,nearPeak,farPeak,folder,tray,shield,open;

    void prepare(ID2D1RenderTarget* target) {
        ComPtr<ID2D1Factory> f;
        target->GetFactory(&f);
        if (f.Get()==factory.Get()) return;
        factory=f;
        const auto style=D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND,D2D1_CAP_STYLE_ROUND,
                                                     D2D1_CAP_STYLE_ROUND,D2D1_LINE_JOIN_ROUND);
        f->CreateStrokeStyle(style,nullptr,0,round.ReleaseAndGetAddressOf());
        page=path(f.Get(),{4.8f,1},{{14.8f,1},{21.5f,7.7f},{21.5f,20.7f},
            {19.2f,23,21.5f,23},{4.8f,23},{2.5f,20.7f,2.5f,23},{2.5f,3.3f},{4.8f,1,2.5f,1}});
        fold=path(f.Get(),{14.8f,1},{{14.8f,6},{16.5f,7.7f,14.8f,7.7f},{21.5f,7.7f}});
        nearPeak=path(f.Get(),{4,16.5f},{{7.6f,12.9f},{10.5f,12.9f,9,11.5f},
            {18.2f,20.6f},{5.4f,20.6f},{4,19.1f,4,20.6f}});
        farPeak=path(f.Get(),{7.5f,20.6f},{{15,12.8f},{18,12.8f,16.5f,11.2f},
            {20,14.8f},{20,19.1f},{18.5f,20.6f,20,20.6f}});
        folder=path(f.Get(),{1,18.5f},{{1,5.6f},{3.4f,3.3f,1,3.3f},{7.7f,3.3f},
            {9.4f,4,8.7f,3.3f},{10.5f,5.1f},{20.7f,5.1f},{23,7.4f,23,5.1f},
            {23,18.5f},{20.7f,20.8f,23,20.8f},{3.3f,20.8f},{1,18.5f,1,20.8f}});
        tray=path(f.Get(),{2,14.5f},{{2,17.6f},{4.7f,20.3f,2,20.3f},
            {19.3f,20.3f},{22,17.6f,22,20.3f},{22,14.5f}},false);
        shield=path(f.Get(),{12,2},{{20.2f,5.3f},{20.2f,10.6f},{12,22,20.2f,18},
            {3.8f,10.6f,3.8f,18},{3.8f,5.3f}});
        open=path(f.Get(),{2.5f,18},{{5.7f,10.6f},{7.4f,9.5f,6.2f,9.5f},{21,9.5f},
            {22,11.3f,22.8f,9.5f},{19,18.8f},{17.3f,20,18.5f,20},{4.2f,20},
            {2.5f,18,2.5f,20},{2.5f,6.4f},{4.5f,4.4f,2.5f,4.4f},{9.2f,4.4f},{11.5f,6.7f},{18.8f,6.7f}},false);
    }
};

struct Pen {
    ID2D1RenderTarget* target;
    ID2D1SolidColorBrush* solid;
    ID2D1StrokeStyle* round;
    float alpha;
    ID2D1Brush* ink=solid;
    ComPtr<ID2D1LinearGradientBrush> gradient;

    void color(unsigned rgb,float opacity=1) {
        solid->SetColor(D2D1::ColorF(rgb,opacity*alpha));
        ink=solid;
    }
    void shade(unsigned top,unsigned bottom,float y0,float y1) {
        const D2D1_GRADIENT_STOP stops[]={{0,D2D1::ColorF(top,alpha)},{1,D2D1::ColorF(bottom,alpha)}};
        ComPtr<ID2D1GradientStopCollection> ramp;
        auto axis=D2D1::LinearGradientBrushProperties({12,y0},{12,y1});
        if (FAILED(target->CreateGradientStopCollection(stops,2,&ramp)) ||
            FAILED(target->CreateLinearGradientBrush(axis,ramp.Get(),gradient.ReleaseAndGetAddressOf())))
            color(bottom);
        else ink=gradient.Get();
    }
    void line(float x,float y,float ex,float ey,float weight=1.85f) {
        target->DrawLine({x,y},{ex,ey},ink,weight,round);
    }
    void circle(float x,float y,float r,float weight=0) {
        const auto shape=D2D1::Ellipse({x,y},r,r);
        if (weight) target->DrawEllipse(shape,ink,weight);
        else target->FillEllipse(shape,ink);
    }
    void box(float left,float top,float right,float bottom,float radius,float weight=0) {
        const auto shape=D2D1::RoundedRect({left,top,right,bottom},radius,radius);
        if (weight) target->DrawRoundedRectangle(shape,ink,weight);
        else target->FillRoundedRectangle(shape,ink);
    }
    void shape(const Geometry& g,float weight=0) {
        if (!g) return;
        if (weight) target->DrawGeometry(g.Get(),ink,weight,round);
        else target->FillGeometry(g.Get(),ink);
    }
};

void document(Pen& p,const Shapes& s,bool photo,unsigned variant) {
    p.shade(0xe7eff9,0xffffff,1,17);
    p.shape(s.page);
    p.color(0x9baabd);
    p.shape(s.page,.75f);
    p.shade(0xffffff,0xd3deed,1,8);
    p.shape(s.fold);
    p.color(0x9baabd,.9f);
    p.shape(s.fold,.65f);
    if (!photo) {
        p.color(0x8ea2bc);
        p.line(6,8,11,8,1.2f);
        p.line(6,12,18,12,1.2f);
        p.line(6,15,18,15,1.2f);
        p.line(6,18,14,18,1.2f);
        return;
    }
    struct Landscape { unsigned sun,ridge,top,base; };
    static constexpr Landscape colors[]={
        {0x449df3,0x209f55,0x6dd453,0x2cab4a},
        {0xed9e9b,0x7855e8,0xc189ff,0x8d56ef},
        {0xb8c854,0x00a090,0x1dd6bf,0x00b093},
        {0xf7a144,0xf06535,0xffa259,0xf57731}
    };
    const auto& c=colors[variant%4];
    p.color(c.sun);
    p.circle(8.6f,7.8f,2.2f);
    p.color(c.ridge);
    p.shape(s.farPeak);
    p.shade(c.top,c.base,12,21);
    p.shape(s.nearPeak);
}

void folder(Pen& p,const Shapes& s) {
    p.color(0x0585fa);
    p.shape(s.folder);
    p.color(0x99e8ff);
    p.box(1.5f,7,22.5f,19.8f,2);
    p.shade(0x35c6ff,0x0798ff,7,20);
    p.box(1.5f,7.65f,22.5f,20.2f,2);
    p.color(0x0070ee,.72f);
    p.shape(s.folder,.55f);
}

void archive(Pen& p) {
    p.shade(0xb07c48,0xd9a96d,9,21);
    p.box(2,5,22,21.3f,2.4f);
    p.color(0x915e2e);
    p.box(2,5,22,21.3f,2.4f,.65f);
    p.shade(0xf6d9aa,0xd0a36d,3,10);
    p.box(1.7f,3,22.3f,10,2.2f);
    p.color(0xa37140);
    p.box(1.7f,3,22.3f,10,2.2f,.65f);
    p.color(0xffedcd,.88f);
    p.line(3.7f,5.5f,20.3f,5.5f,.8f);
    p.color(0x895729,.5f);
    p.box(9.6f,6.1f,14.4f,14,.65f);
    p.shade(0xffebc6,0xe8bd89,5,13);
    p.box(10,5.4f,14,13.3f,.5f);
}

void paint(Pen& p,const Shapes& s,Icon icon,unsigned variant) {
    switch(icon) {
        case Icon::folder: folder(p,s); break;
        case Icon::archive: archive(p); break;
        case Icon::image: case Icon::file: document(p,s,icon==Icon::image,variant); break;
        case Icon::back: case Icon::forward: case Icon::chevron: {
            const bool back=icon==Icon::back;
            const float end=back?8:16;
            p.line(24-end,4,end,12,2);
            p.line(end,12,24-end,20,2);
            break;
        }
        case Icon::down:
            p.line(4,8,12,16,2); p.line(12,16,20,8,2);
            break;
        case Icon::search: case Icon::zoomIn: case Icon::zoomOut:
            p.circle(10,10,7.35f,1.85f);
            p.line(15.3f,15.3f,21.3f,21.3f,2);
            if (icon!=Icon::search) p.line(7.2f,10,12.8f,10,1.65f);
            if (icon==Icon::zoomIn) p.line(10,7.2f,10,12.8f,1.65f);
            break;
        case Icon::more:
            if (!variant) p.circle(12,12,10,1.65f);
            for (float x:{6,12,18}) p.circle(x,12,variant?1.65f:1.45f);
            break;
        case Icon::add:
            p.line(4,12,20,12); p.line(12,4,12,20);
            break;
        case Icon::settings:
            for (int i=0;i<3;++i) {
                const float cx=i==1?8:16,y=5.f+7*i;
                p.line(2.5f,y,cx-2.3f,y,1.5f); p.line(cx+2.3f,y,21.5f,y,1.5f);
                p.circle(cx,y,2.3f,1.5f);
            }
            break;
        case Icon::download: case Icon::drop: case Icon::upload: {
            const float weight=icon==Icon::drop?1.15f:1.85f;
            const bool up=icon==Icon::upload;
            const float tip=up?3.f:13.f,wing=up?7.f:9.f;
            p.shape(s.tray,weight);
            p.line(12,3,12,13,weight);
            p.line(8,wing,12,tip,weight); p.line(12,tip,16,wing,weight);
            break;
        }
        case Icon::sidebar:
            p.box(1.6f,3.6f,22.4f,20.4f,2.6f,1.6f);
            p.line(8.6f,4,8.6f,20,1.5f);
            p.circle(5.1f,7.9f,1); p.circle(5.1f,11.6f,1);
            break;
        case Icon::info:
            p.circle(12,12,9.7f,1.85f);
            p.circle(12,7.6f,1.25f);
            p.line(12,11.3f,12,16.4f,2.1f);
            break;
        case Icon::minus:
            if (!variant) p.circle(12,12,10,1.65f);
            p.line(variant?4.f:8.f,12,variant?20.f:16.f,12);
            break;
        case Icon::close:
            p.line(5,5,19,19); p.line(19,5,5,19);
            break;
        case Icon::check:
            p.line(3.5f,12.5f,9.1f,18.1f,2.45f); p.line(9.1f,18.1f,20.6f,5.9f,2.45f);
            break;
        case Icon::verify:
            p.shape(s.shield,1.75f);
            p.line(8.1f,11.5f,11,14.4f); p.line(11,14.4f,16.3f,8.9f);
            break;
        case Icon::open: p.shape(s.open,1.6f); break;
        case Icon::grid:
            for (float y:{3,14}) for (float x:{3,14}) p.box(x,y,x+7,y+7,1.6f,1.7f);
            break;
        case Icon::list:
            for (float y:{5,12,19}) {
                p.circle(3.5f,y,1.45f);
                p.line(8,y,21,y);
            }
            break;
    }
}
} // namespace

void drawIcon(ID2D1RenderTarget* target,Icon icon,float x,float y,float size,
              D2D1_COLOR_F foreground,unsigned variant) {
    if (!target || !(size>0) || !(foreground.a>0)) return;
    thread_local Shapes shapes;
    shapes.prepare(target);
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(target->CreateSolidColorBrush(foreground,&brush))) return;
    D2D1::Matrix3x2F previous;
    target->GetTransform(&previous);
    const float scale=size/24.f;
    target->SetTransform(D2D1::Matrix3x2F(scale,0,0,scale,x,y)*previous);
    Pen pen{target,brush.Get(),shapes.round.Get(),foreground.a,brush.Get(),{}};
    paint(pen,shapes,icon,variant);
    target->SetTransform(previous);
}
} // namespace mica::win2
