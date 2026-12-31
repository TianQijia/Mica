#include "ui.hpp"
#include "../../../engine/gpu/d3d11/gpu_windows.hpp"
#include <windowsx.h>

namespace mica {
namespace gp=Gdiplus;
namespace {
constexpr int detailsId=4001,revealId=4002;
constexpr wchar_t className[]=L"MicaWindow";
constexpr COLORREF warning=RGB(161,63,47),teal=RGB(39,88,91);
using Color=gp::Color;

void rounded(gp::Graphics& g,float x,float y,float w,float h,float radius,
             Color color,gp::Pen* edge=nullptr) {
    const float d=radius*2;
    gp::GraphicsPath p;
    p.AddArc(x,y,d,d,180,90);
    p.AddArc(x+w-d,y,d,d,270,90);
    p.AddArc(x+w-d,y+h-d,d,d,0,90);
    p.AddArc(x,y+h-d,d,d,90,90);
    p.CloseFigure();
    gp::SolidBrush brush(color);
    g.FillPath(&brush,&p);
    if(edge)g.DrawPath(edge,&p);
}
void drawAppIcon(HDC dc,int x,int y,int size) {
    auto icon=LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(101),IMAGE_ICON,size,size,LR_SHARED);
    DrawIconEx(dc,x,y,HICON(icon),size,size,0,nullptr,DI_NORMAL);
}
void setSmallIcon(HWND hwnd,UINT dpi) {
    const int size=GetSystemMetricsForDpi(SM_CXSMICON,dpi);
    auto icon=LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(101),IMAGE_ICON,size,size,LR_SHARED);
    if(icon)SendMessageW(hwnd,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(icon));
}
void chosen(HWND w,HFONT font){SendMessageW(w,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);}
LRESULT CALLBACK hover(HWND item,UINT message,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR) {
    if(message==WM_MOUSEMOVE&&!GetPropW(item,L"hover")){
        TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,item,0};
        TrackMouseEvent(&track);
        SetPropW(item,L"hover",HANDLE(1));
        InvalidateRect(item,nullptr,FALSE);
    }
    if(message==WM_MOUSELEAVE){
        RemovePropW(item,L"hover");
        InvalidateRect(item,nullptr,FALSE);
    }
    return DefSubclassProc(item,message,wp,lp);
}
}

Text value(HWND item) {
    Text s(GetWindowTextLengthW(item)+1,0);
    s.resize(GetWindowTextW(item,s.data(),int(s.size())));
    return s;
}
void fill(HDC dc,RECT r,COLORREF color) {
    SetDCBrushColor(dc,color);
    FillRect(dc,&r,HBRUSH(GetStockObject(DC_BRUSH)));
}
Window::~Window() {
    if(job.valid())job.wait();
    for(auto face:faces)DeleteObject(face);
}
void Window::fonts() {
    const int sizes[]={14,13,14,19,24};
    HFONT created[FaceCount]{};
    for(int i=0;i<FaceCount;i++){
        created[i]=CreateFontW(-px(sizes[i]),0,0,0,i>=Bold?FW_SEMIBOLD:FW_NORMAL,
            FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY,DEFAULT_PITCH,i==Title?L"Georgia":L"Microsoft YaHei UI");
    }
    for(HWND child=GetWindow(hwnd,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT))
        chosen(child,created[Body]);
    for(int i=0;i<FaceCount;i++){
        if(faces[i])DeleteObject(faces[i]);
        faces[i]=created[i];
    }
}
void Window::text(HDC dc,const Text& s,RECT r,Face font,COLORREF color,UINT align) {
    SetTextColor(dc,color);
    SetBkMode(dc,TRANSPARENT);
    const auto old=SelectObject(dc,faces[font]);
    DrawTextW(dc,s.c_str(),int(s.size()),&r,align|DT_NOPREFIX|DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS);
    SelectObject(dc,old);
}

HWND Window::control(const wchar_t* type,const wchar_t* label,int id,DWORD style,DWORD extra) {
    auto item=CreateWindowExW(extra,type,label,WS_CHILD|WS_VISIBLE|WS_TABSTOP|style,
        0,0,0,0,hwnd,HMENU(INT_PTR(id)),GetModuleHandleW(nullptr),nullptr);
    if(!item)throw std::runtime_error("无法创建窗口控件。");
    chosen(item,faces[Body]);
    return item;
}
HWND Window::button(int id,const wchar_t* label,bool primary) {
    auto item=control(L"BUTTON",label,id,BS_OWNERDRAW);
    if(primary)SetPropW(item,L"primary",HANDLE(1));
    SetWindowSubclass(item,hover,1,0);
    return item;
}
HWND Window::combo(int id) {
    auto item=control(WC_COMBOBOXW,L"",id,CBS_DROPDOWNLIST|WS_VSCROLL);
    SendMessageW(item,CB_SETMINVISIBLE,10,0);
    SendMessageW(item,CB_SETDROPPEDWIDTH,px(field),0);
    return item;
}
void Window::deviceCombo(int id) {
    devices=combo(id);
    add(devices,L"自动选择");
    deviceIds.push_back(L"auto");
    for(const auto& adapter:shp::gpuAdapters()){
        add(devices,wide(adapter.name).c_str());
        deviceIds.push_back(std::to_wstring(adapter.index));
    }
    add(devices,L"仅 CPU");
    deviceIds.push_back(L"cpu");
    select(devices,hasGpu()?0:int(deviceIds.size())-1);
}
static Text scoreValue(const shmode::Choice& m,int column) {
    if(m.id==shmode::Auto)return L"—";
    const int value=shscores::table[m.id].points[column];
    return value?std::to_wstring(value):L"—";
}
void Window::scoreMenu(int id){
    static constexpr wchar_t scoreGuide[]=
        L"Windows x64 单图实测 · Core Ultra 7 265 + RTX 5060。两种位宽和所有显卡共用这份参考分。\n"
        L"FUS1 各项为 100，越高越好。打开速度按内存解码计算。— 表示自动选优或没有该档实测。\n"
        L"◆ 为 2,843 张 QOI 图片的帕累托前沿。* 是同一批 13 张图片的参考分，不参与全量排名。\n"
        L"单图计入 SHC 封装、校验和透明度。归档还需计入原文件还原数据。";
    codec=control(WC_COMBOBOXW,L"",id,CBS_DROPDOWNLIST|CBS_OWNERDRAWFIXED|CBS_HASSTRINGS|WS_VSCROLL);
    SendMessageW(codec,CB_SETMINVISIBLE,10,0);
    for(auto& m:shmode::choices){
        if(m.gpu()&&!hasGpu())continue;
        modes.push_back(m);
        // Keep real strings for keyboard lookup, screen readers and WM_GETTEXT.
        Text title=wide(m.label);
        if(m.id!=shmode::Auto){
            title+=m.gpu()?L" · GPU":L" · CPU";
            if(shscores::table[m.id].front)title+=L" ◆ 帕累托前沿";
            if(shscores::table[m.id].sample)title+=L" * 13 张抽样";
        }
        for(int i=0;i<3;i++)title+=L"  "+Text(scoreColumns[i])+L" "+scoreValue(m,i);
        add(codec,title.c_str());
    }
    select(codec,0);
    scoreTip=CreateWindowExW(WS_EX_TOPMOST,TOOLTIPS_CLASSW,nullptr,
        WS_POPUP|TTS_ALWAYSTIP|TTS_NOPREFIX,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,
        hwnd,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(scoreTip){
        TOOLINFOW info{};
        info.cbSize=sizeof(info);info.hwnd=hwnd;
        info.uFlags=TTF_IDISHWND|TTF_SUBCLASS;
        info.uId=reinterpret_cast<UINT_PTR>(codec);
        info.lpszText=const_cast<wchar_t*>(scoreGuide);
        SendMessageW(scoreTip,TTM_SETMAXTIPWIDTH,0,px(380));
        SendMessageW(scoreTip,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&info));
    }
}
void Window::useCpuAlternative(){
    const auto target=selectedMode().cpuAlternative();
    for(size_t i=0;i<modes.size();i++)if(modes[i].id==target){select(codec,int(i));return;}
}
void Window::layoutScores(){
    SendMessageW(codec,CB_SETITEMHEIGHT,0,px(26));
    SendMessageW(codec,CB_SETITEMHEIGHT,WPARAM(-1),px(21));
    SendMessageW(codec,CB_SETDROPPEDWIDTH,px(476),0);
    SendMessageW(devices,CB_SETDROPPEDWIDTH,px(field),0);
    if(scoreTip)SendMessageW(scoreTip,TTM_SETMAXTIPWIDTH,0,px(380));
}
void Window::scoreHeader(HDC dc,const wchar_t* title,int y,int h){
    const int x=split+pad;
    text(dc,title,rect(x,y,72,h),Bold);
    for(int i=0;i<3;i++)
        text(dc,scoreColumns[i],rect(x+field-23-(3-i)*57,y,57,h),Small,muted,DT_RIGHT);
}
void Window::drawScore(const DRAWITEMSTRUCT& item){
    const bool closed=item.itemState&ODS_COMBOBOXEDIT;
    const bool selected=item.itemState&ODS_SELECTED;
    const auto fg=GetSysColor((item.itemState&ODS_DISABLED)?COLOR_GRAYTEXT:
                              selected?COLOR_HIGHLIGHTTEXT:COLOR_WINDOWTEXT);
    const auto dc=item.hDC;
    const auto r=item.rcItem;
    fill(dc,r,GetSysColor(selected?COLOR_HIGHLIGHT:COLOR_WINDOW));
    if(item.itemID>=modes.size())return;
    const auto& m=modes[item.itemID];
    const int gap=px(closed?57:82),right=r.right-px(closed?3:12);
    const int x=r.left+px(closed?2:9);
    const bool fixed=m.id!=shmode::Auto;
    const wchar_t* marker=!fixed?L"":shscores::table[m.id].front?L"◆":shscores::table[m.id].sample?L"*":L"";
    const int indent=closed&&!*marker?0:16;
    if(*marker)text(dc,marker,{x,r.top,x+px(16),r.bottom},Small,fg);
    Text label=wide(closed?m.brief:m.label);
    if(fixed&&(!closed||m.id==shmode::PyramidGPU||m.id==shmode::PyramidCPU||
        m.id==shmode::FastGPU||m.id==shmode::FastCPU))label+=m.gpu()?L" GPU":L" CPU";
    text(dc,label,{x+px(indent),r.top,right-2*gap-px(closed?29:34),r.bottom},closed?Small:Body,fg);
    for(int i=0;i<3;i++){
        int end=right-(2-i)*gap;
        Text value=scoreValue(m,i);
        if(!closed&&m.id==shscores::count)value=Text(scoreColumns[i])+L"  "+value;
        text(dc,value,{end-gap,r.top,end,r.bottom},Small,fg,DT_RIGHT);
    }
    if((item.itemState&ODS_FOCUS)&&!(item.itemState&ODS_NOFOCUSRECT))DrawFocusRect(dc,&r);
}
void Window::place(HWND item,int x,int y,int w,int h) {
    auto r=rect(x,y,w,h);
    MoveWindow(item,r.left,r.top,r.right-r.left,r.bottom-r.top,TRUE);
}
void Window::drawButton(const DRAWITEMSTRUCT& item) {
    const bool primary=GetPropW(item.hwndItem,L"primary"),hot=GetPropW(item.hwndItem,L"hover");
    const bool pressed=item.itemState&ODS_SELECTED,disabled=item.itemState&ODS_DISABLED;
    auto dc=item.hDC;
    auto r=item.rcItem;
    fill(dc,r,paper);
    Color bg=disabled?Color(243,244,240):pressed?Color(215,232,226):hot?Color(233,243,238):Color(255,255,253);
    if(primary)bg=disabled?Color(190,205,200):pressed?Color(22,61,65):hot?Color(47,107,108):Color(39,88,91);
    {
        gp::Graphics g(dc);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        gp::Pen border(disabled?Color(225,229,224):Color(192,207,202),1.f);
        rounded(g,1,1,float(r.right-2),float(r.bottom-2),float(px(6)),bg,primary?nullptr:&border);
    }
    text(dc,value(item.hwndItem),r,primary?Bold:Body,primary?RGB(255,255,255):disabled?RGB(140,157,155):teal,DT_CENTER);
    if((item.itemState&ODS_FOCUS)&&!(item.itemState&ODS_NOFOCUSRECT)){
        InflateRect(&r,-px(4),-px(4));
        DrawFocusRect(dc,&r);
    }
}

void Window::placeholder(HDC dc,bool archive,const Text& heading,const Text& hint) {
    const int center=split/2,mid=(top+bottom)/2;
    const bool small=bodyHeight()<255;
    const int mark=mid-(small?32:48),margin=small?12:22;
    {
        gp::Graphics g(dc);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        g.ScaleTransform(dpi/96.f,dpi/96.f);
        gp::Pen edge(Color(180,199,190),1.3f);
        edge.SetDashStyle(gp::DashStyleDash);
        rounded(g,float(margin),float(top+margin),float(split-2*margin),float(bodyHeight()-2*margin),12,Color(243,245,239),&edge);
        g.TranslateTransform(float(center),float(mark));
        if(small)g.ScaleTransform(.72f,.72f);
        if(archive){
            rounded(g,-65,-51,56,26,7,Color(148,182,170));
            rounded(g,-65,-41,130,83,8,Color(148,182,170));
            rounded(g,-56,-32,112,58,5,Color(255,253,246));
            for(int i=0;i<2;++i)rounded(g,-46,float(-24+i*7),float(73-i*24),2,1,Color(207,222,214));
            rounded(g,-69,-6,138,56,7,Color(49,100,96));
        }else{
            rounded(g,-49,-50,115,87,7,Color(159,190,178));
            rounded(g,-64,-37,117,87,7,Color(255,253,246),&edge);
            rounded(g,-56,-29,101,70,5,Color(221,234,224));
            gp::SolidBrush sun(Color(193,96,70)),mountain(Color(55,107,103)),hill(Color(135,172,153));
            g.FillEllipse(&sun,7,-18,17,17);
            gp::Point back[]={{-55,34},{-10,16},{21,2},{44,17},{44,38},{-55,38}};
            gp::Point front[]={{-55,13},{-33,0},{0,21},{44,36},{44,39},{-55,39}};
            g.FillPolygon(&hill,back,int(std::size(back)));
            g.FillPolygon(&mountain,front,int(std::size(front)));
        }
    }
    if(archive)drawAppIcon(dc,px(center-(small?12:16)),px(mark+4),px(small?24:32));
    text(dc,heading,rect(18,mid+(small?12:24),split-36,32),Heading,ink,DT_CENTER);
    text(dc,hint,rect(18,mid+(small?46:62),split-36,24),Body,muted,DT_CENTER);
}

void Window::refresh() {
    update();
    show(details,!busy()&&!log.empty());
    show(reveal,!busy()&&!result.empty());
    InvalidateRect(hwnd,nullptr,FALSE);
}
void Window::resize() {
    RECT client{};
    GetClientRect(hwnd,&client);
    width=dip(client.right);height=dip(client.bottom);
    split=width-rail;
    pad=compact()?16:22;
    field=rail-2*pad;
    top=compact()?54:74;
    bottom=height-(compact()?44:56);
    const int row=bottom+(height-bottom-34)/2;
    place(details,width-98,row,76,34);
    place(reveal,width-214,row,108,34);
    layout();
    InvalidateRect(hwnd,nullptr,FALSE);
}
void Window::report(Text message,Text detail,Path output,bool error) {
    status=std::move(message);log=std::move(detail);result=std::move(output);failed=error;
    if(details)refresh();
}
void Window::start(Text message,std::function<Finish()> work) {
    if(busy())return;
    stage.clear();percent=-1;started=GetTickCount64();
    if(!SetTimer(hwnd,1,60,nullptr))throw std::runtime_error("无法启动任务监视器。");
    job=std::async(std::launch::async,std::move(work));
    report(std::move(message));
}
void Window::progress(int pct,Text title) {
    std::lock_guard<std::mutex> lock(guard);
    percent=pct;stage=std::move(title);
}
void Window::poll() {
    if(busy() && job.wait_for(std::chrono::seconds(0))!=std::future_status::ready){
        RECT footer=rect(0,bottom,width,height-bottom);
        InvalidateRect(hwnd,&footer,FALSE);
        return;
    }
    KillTimer(hwnd,1);
    if(busy()){
        auto complete=job.get();
        complete();
    }
}

void Window::paint(HDC dc) {
    RECT area;
    GetClientRect(hwnd,&area);
    fill(dc,area,paper);
    fill(dc,rect(0,top,split,bottom-top),canvas);
    fill(dc,rect(split,top,1,bottom-top),rule);
    fill(dc,rect(0,top-1,width,1),rule);
    fill(dc,rect(0,bottom,width,1),rule);
    if(compact()){
        drawAppIcon(dc,px(14),px(11),px(32));
        text(dc,name,rect(56,0,196,top),Title);
    }else{
        drawAppIcon(dc,px(22),px(17),px(40));
        text(dc,name,rect(76,10,244,32),Title);
        text(dc,caption,rect(77,41,300,20),Small,muted);
    }
    auto body=rect(0,top,width,bottom-top);
    if(RectVisible(dc,&body))draw(dc);
    Text display=status;
    int end=width-22;
    if(busy()){
        std::lock_guard<std::mutex> lock(guard);
        if(!stage.empty())display=stage;
        const int span=width/5;
        if(percent<0){
            const int left=int((GetTickCount64()/3)%(width+span))-span;
            fill(dc,rect(left,bottom,span,3),teal);
        }else{
            fill(dc,rect(0,bottom,width*percent/100,3),teal);
            text(dc,std::to_wstring(percent)+L"%",rect(width-83,bottom,61,height-bottom),Bold,teal,DT_RIGHT);
            end-=76;
        }
        const auto elapsed=(GetTickCount64()-started)/1000;
        if(elapsed){
            Text duration=L"已用 "+std::to_wstring(elapsed/60)+L":"+
                          (elapsed%60<10?L"0":L"")+std::to_wstring(elapsed%60);
            text(dc,duration,rect(end-110,bottom,110,height-bottom),Body,muted,DT_RIGHT);
            end-=122;
        }
    }else end-=result.empty()?(log.empty()?0:86):204;
    text(dc,display,rect(22,bottom,end-22,height-bottom),Body,failed?warning:muted);
}

LRESULT CALLBACK Window::proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    auto* app=reinterpret_cast<Window*>(GetWindowLongPtrW(w,GWLP_USERDATA));
    if(msg==WM_NCCREATE){
        app=static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        app->hwnd=w;
        SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(app));
    }
    if(!app||!app->details)return DefWindowProcW(w,msg,wp,lp);
    try{return app->handle(msg,wp,lp);}
    catch(const std::exception& e){
        auto error=wide(e.what());
        app->report(error.substr(0,error.find_first_of(L"\r\n")),error,{},true);
    }
    return 0;
}
LRESULT Window::handle(UINT msg,WPARAM wp,LPARAM lp) {
    switch(msg){
    case WM_GETMINMAXINFO:{
        auto& m=*reinterpret_cast<MINMAXINFO*>(lp);
        RECT r=rect(0,0,680,320);
        AdjustWindowRectExForDpi(&r,WS_OVERLAPPEDWINDOW,FALSE,WS_EX_ACCEPTFILES,dpi);
        m.ptMinTrackSize={r.right-r.left,r.bottom-r.top};
        return 0;
    }
    case WM_DPICHANGED:{
        dpi=HIWORD(wp);fonts();setSmallIcon(hwnd,dpi);
        const auto& r=*reinterpret_cast<RECT*>(lp);
        SetWindowPos(hwnd,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
        resize();return 0;
    }
    case WM_SIZE:if(wp!=SIZE_MINIMIZED)resize();return 0;
    case WM_ERASEBKGND:return 1;
    case WM_PRINTCLIENT:paint(HDC(wp));return 0;
    case WM_DRAWITEM:{
        auto& item=*reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        if(item.CtlType==ODT_BUTTON){drawButton(item);return TRUE;}
        if(item.CtlType==ODT_COMBOBOX&&item.hwndItem==codec){drawScore(item);return TRUE;}
        break;
    }
    case WM_PAINT:{
        PAINTSTRUCT ps{};
        auto target=BeginPaint(hwnd,&ps);
        auto r=ps.rcPaint;
        auto buffer=CreateCompatibleDC(target);
        int w=r.right-r.left,h=r.bottom-r.top;
        auto bitmap=CreateCompatibleBitmap(target,w,h);
        if(buffer&&bitmap){
            auto old=SelectObject(buffer,bitmap);
            SetViewportOrgEx(buffer,-r.left,-r.top,nullptr);
            paint(buffer);
            BitBlt(target,r.left,r.top,w,h,buffer,r.left,r.top,SRCCOPY);
            SelectObject(buffer,old);
        }else paint(target);
        DeleteObject(bitmap);DeleteDC(buffer);
        EndPaint(hwnd,&ps);
        return 0;
    }
    case WM_DROPFILES:{
        auto handle=HDROP(wp);
        Paths paths;
        const UINT count=DragQueryFileW(handle,0xffffffff,nullptr,0);
        for(UINT i=0;i<count&&!busy();i++){
            Text path(DragQueryFileW(handle,i,nullptr,0)+1,0);
            path.resize(DragQueryFileW(handle,i,path.data(),UINT(path.size())));
            paths.emplace_back(path);
        }
        DragFinish(handle);
        if(!paths.empty())drop(std::move(paths));
        return 0;
    }
    case WM_COMMAND:
        if(busy())return 0;
        if(LOWORD(wp)==detailsId)MessageBoxW(hwnd,log.c_str(),name,MB_OK|(failed?MB_ICONERROR:MB_ICONINFORMATION));
        else if(LOWORD(wp)==revealId)revealFile(result);
        else action(LOWORD(wp),HIWORD(wp));
        return 0;
    case WM_TIMER:if(wp==1)poll();return 0;
    case WM_CLOSE:
        if(busy()){
            MessageBoxW(hwnd,L"任务正在运行，请等待完成后再关闭窗口。",name,MB_OK|MB_ICONINFORMATION);
            return 0;
        }
        DestroyWindow(hwnd);return 0;
    case WM_DESTROY:PostQuitMessage(0);return 0;
    }
    if(message(msg,wp,lp))return 0;
    return DefWindowProcW(hwnd,msg,wp,lp);
}

int Window::run(int cmdShow) {
    if(FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)))return 1;
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_WIN95_CLASSES|ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    ULONG_PTR token=0;
    gp::GdiplusStartupInput options;
    if(gp::GdiplusStartup(&token,&options,nullptr)!=gp::Ok){CoUninitialize();return 1;}
    int code=0;
    try{
        dpi=GetDpiForSystem();
        const int sm=GetSystemMetricsForDpi(SM_CXSMICON,dpi);
        WNDCLASSEXW wc{};
        wc.cbSize=sizeof(wc);
        wc.hInstance=GetModuleHandleW(nullptr);
        wc.lpszClassName=className;
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        wc.hIcon=LoadIconW(wc.hInstance,MAKEINTRESOURCEW(101));
        wc.hIconSm=HICON(LoadImageW(wc.hInstance,MAKEINTRESOURCEW(101),IMAGE_ICON,sm,sm,LR_SHARED));
        wc.style=CS_DBLCLKS;
        wc.lpfnWndProc=proc;
        RegisterClassExW(&wc);
        RECT area{};
        SystemParametersInfoW(SPI_GETWORKAREA,0,&area,0);
        const int w=std::min(px(1100),int(area.right-area.left));
        const int h=std::min(px(716),int(area.bottom-area.top));
        if(!CreateWindowExW(WS_EX_ACCEPTFILES,className,name,WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,
            (area.left+area.right-w)/2,(area.top+area.bottom-h)/2,w,h,nullptr,nullptr,wc.hInstance,this))
            throw std::runtime_error("无法创建 Mica 窗口。");
        dpi=GetDpiForWindow(hwnd);
        setSmallIcon(hwnd,dpi);
        fonts();
        setup();
        reveal=button(revealId,L"定位文件");
        details=button(detailsId,L"详情");
        resize();refresh();
        ShowWindow(hwnd,cmdShow);
        UpdateWindow(hwnd);
        int count=0;
        auto argv=CommandLineToArgvW(GetCommandLineW(),&count);
        try{
            Paths files;
            if(argv)for(int i=1;i<count;i++)
                if(*argv[i])files.push_back(normalizePath(Path(argv[i])));
            LocalFree(argv);argv=nullptr;
            if(!files.empty())drop(std::move(files));
        }catch(const std::exception& e){
            if(argv)LocalFree(argv);
            report(wide(e.what()),wide(e.what()),{},true);
        }
        MSG msg{};
        while(GetMessageW(&msg,nullptr,0,0)>0){
            if(msg.message==WM_KEYDOWN&&!busy()){
                const bool ctrl=GetKeyState(VK_CONTROL)<0;
                try{
                    if(ctrl&&msg.wParam=='O'){open();continue;}
                    if(key(unsigned(msg.wParam),ctrl))continue;
                }catch(const std::exception& e){report(wide(e.what()),wide(e.what()),{},true);}
            }
            if(!IsDialogMessageW(hwnd,&msg)){
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
    }catch(const std::exception& e){
        MessageBoxW(hwnd,wide(e.what()).c_str(),name,MB_OK|MB_ICONERROR);
        code=1;
    }
    gp::GdiplusShutdown(token);
    CoUninitialize();
    return code;
}
}
