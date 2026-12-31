#pragma once
#include <windows.h>
#include "../../../engine/image/services/scores.hpp"
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace mica {
using Text=std::wstring;
using Path=std::filesystem::path;
using Paths=std::vector<Path>;
using Args=std::vector<Text>;
using Finish=std::function<void()>;

Text wide(std::string_view s);
std::string utf8(const Text& s);
Text bytes(uint64_t n);
Text value(HWND item);
Path normalizePath(Path path);
Path longPath(const Path& path);
bool pathMissing(const Path& path);
void revealFile(const Path& path);

Paths pick(HWND owner,const wchar_t* title,const COMDLG_FILTERSPEC& filter,
           bool multiple=false,bool folders=false);
Path save(HWND owner,const wchar_t* title,const COMDLG_FILTERSPEC& filter,
          const wchar_t* ext,const Path& suggestion);

inline constexpr const wchar_t* scoreColumns[]={L"省空间",L"压缩速度",L"打开速度"};
inline constexpr wchar_t scoreLegend[]=L"Win x64 · QOI · ◆ 前沿 · * 13 张抽样";

inline void add(HWND box,const wchar_t* label) {
    SendMessageW(box,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label));
}
inline int selection(HWND box) {return int(SendMessageW(box,CB_GETCURSEL,0,0));}
inline void select(HWND box,int i) {SendMessageW(box,CB_SETCURSEL,i,0);}
inline void show(HWND item,bool on) {ShowWindow(item,on?SW_SHOWNA:SW_HIDE);}
inline void enable(HWND item,bool on) {EnableWindow(item,on);}
inline constexpr COLORREF ink=RGB(32,63,65),muted=RGB(80,105,103),rule=RGB(218,224,218);
inline constexpr COLORREF paper=RGB(252,251,247),canvas=RGB(239,241,235);
void fill(HDC dc,RECT r,COLORREF color);

// One worker per window. Only the returned continuation runs on the UI
// thread. Closing never interrupts the CLI during staged publication.
class Window {
public:
    Window(const wchar_t* name,const wchar_t* caption):name(name),caption(caption){}
    virtual ~Window();
    int run(int cmdShow);

protected:
    const wchar_t* const name;
    HWND hwnd=nullptr,devices=nullptr;
    int width=0,height=0,split=0,bottom=0,top=74;
    static constexpr int rail=306;
    int pad=22,field=rail-2*pad;
    // Work in device-independent pixels. At 150% even a 1366×768 display
    // can have less than 430 DIPs of client height after window chrome.
    bool compact()const{return height<510||width<812;}
    int bodyHeight()const{return bottom-top;}
    bool busy()const{return job.valid();}
    bool hasGpu()const{return deviceIds.size()>2;}
    Text device()const{return deviceIds.at(selection(devices));}
    int px(int n)const{return MulDiv(n,int(dpi),96);}
    int dip(int n)const{return MulDiv(n,96,int(dpi));}
    RECT rect(int x,int y,int w,int h)const{return {px(x),px(y),px(x+w),px(y+h)};}
    void place(HWND item,int x,int y,int w,int h);
    HWND control(const wchar_t* type,const wchar_t* label,int id,DWORD style,DWORD extra=0);
    HWND button(int id,const wchar_t* text,bool primary=false);
    HWND combo(int id);
    void deviceCombo(int id);
    HWND codec=nullptr,scoreTip=nullptr;
    std::vector<shmode::Choice> modes;
    const shmode::Choice& selectedMode()const{return modes.at(selection(codec));}
    void scoreMenu(int id);
    void layoutScores();
    void scoreHeader(HDC dc,const wchar_t* title,int y,int h);
    void drawScore(const DRAWITEMSTRUCT& item);
    void useCpuAlternative();

    enum Face {Body,Small,Bold,Heading,Title,FaceCount};
    void text(HDC dc,const Text& s,RECT r,Face font=Body,COLORREF color=ink,UINT align=DT_LEFT);
    void placeholder(HDC dc,bool archive,const Text& heading,const Text& hint);
    void refresh();
    void report(Text message,Text detail={},Path output={},bool error=false);
    void start(Text message,std::function<Finish()> work);
    void progress(int percent,Text stage);
    // Runs the local CLI with an isolated environment and streams TSV rows
    // to the caller. Only the worker calls this function.
    Text command(const wchar_t* exe,const Args& args,const Text& gpu=L"auto",
                 const std::function<void(std::string_view)>& row={});

    virtual void setup()=0;
    virtual void layout()=0;
    virtual void update()=0;
    virtual void draw(HDC dc)=0;
    virtual void open()=0;
    virtual void drop(Paths files)=0;
    virtual void action(int id,int event)=0;
    virtual bool key(unsigned,bool){return false;}
    virtual bool message(UINT,WPARAM,LPARAM){return false;}

private:
    static LRESULT CALLBACK proc(HWND,UINT,WPARAM,LPARAM);
    LRESULT handle(UINT,WPARAM,LPARAM);
    void fonts();
    void resize();
    void paint(HDC);
    void drawButton(const DRAWITEMSTRUCT& item);
    void poll();

    const wchar_t* const caption;
    Args deviceIds;
    UINT dpi=96;
    HFONT faces[FaceCount]{};
    HWND details=nullptr,reveal=nullptr;
    Text status,log;
    Path result;
    bool failed=false;
    std::future<Finish> job;
    std::mutex guard;
    Text stage;
    ULONGLONG started=0;
    int percent=-1;
};
}
