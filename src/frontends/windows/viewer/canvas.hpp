#pragma once
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <map>
#include <string>
#include <vector>
#include "surface.hpp"
#include "icons.hpp"

namespace mica::win2 {
using Microsoft::WRL::ComPtr;
using Rect=D2D1_RECT_F;
using Color=D2D1_COLOR_F;
using Text=std::wstring;
inline Color rgb(UINT code,float alpha=1){return D2D1::ColorF(code,alpha);}
inline Rect box(float x,float y,float w,float h){return {x,y,x+w,y+h};}
inline float width(Rect r){return r.right-r.left;}
inline float height(Rect r){return r.bottom-r.top;}
inline bool contains(Rect r,float x,float y){return x>=r.left&&x<r.right&&y>=r.top&&y<r.bottom;}
inline Rect inset(Rect r,float d){return {r.left+d,r.top+d,r.right-d,r.bottom-d};}
enum class Align {left,center,right};

class Canvas {
    ComPtr<ID2D1Factory> factory;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<ID2D1DCRenderTarget> target;
    ComPtr<ID2D1SolidColorBrush> solid;
    ComPtr<ID2D1StrokeStyle> dash;
    std::map<int,ComPtr<IDWriteTextFormat>> fonts;
    HDC dc=nullptr;
    HBITMAP dib=nullptr;
    HGDIOBJ previous=nullptr;
    int pxW=0,pxH=0;
    float factor=1;
    struct Tile {ComPtr<ID2D1Bitmap> bitmap; Rect source;};
    std::vector<Tile> tiles;
    void dropDC();
    ID2D1Brush* brush(Color c);
public:
    Canvas();
    ~Canvas();
    void begin(int w,int h,UINT dpi);
    void finish(HDC destination);
    void releaseImage(){std::vector<Tile>().swap(tiles);}
    void picture(const Surface& s, Rect bounds, bool nearest);
    void fill(Rect r,Color c,float radius=0);
    void stroke(Rect r,Color c,float radius=0,float weight=1,bool dashed=false);
    void gradient(Rect r,Color top,Color bottom,float radius=0);
    void line(float x,float y,float xx,float yy,Color c);
    void text(const Text& label,Rect r,float size,Color c,bool bold=false,Align align=Align::left);
    void icon(Icon type,float x,float y,float size,Color c,unsigned variant=0){
        drawIcon(target.Get(),type,x,y,size,c,variant);
    }
    void clip(Rect r){target->PushAxisAlignedClip(r,D2D1_ANTIALIAS_MODE_ALIASED);}
    void unclip(){target->PopAxisAlignedClip();}
};
} // namespace mica::win2
