#include "app.hpp"
#include <dwmapi.h>
#include <uxtheme.h>
#include <shellapi.h>
#include <windowsx.h>
#include <cmath>
#include <cwchar>
#include <memory>

namespace mica::win2 {
namespace {
constexpr auto windowClass=L"MicaViewer2";
constexpr auto style=WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN;

// The original viewer API exposes only aggregate progress. Never infer
// device activity from the requested backend or the overall percentage.
template<class Event>
std::array<WorkLine,2> workLines(const Event&,long) { return {}; }

template<class Event>
auto workLines(const Event& e,int) -> decltype((void)e.cpu,(void)e.gpu,std::array<WorkLine,2>{}) {
    auto format=[](const auto& lane) -> WorkLine {
        if (!lane.total || lane.backend==gsc::Backend::automatic) return {};
        Text status=lane.backend==gsc::Backend::cpu?L"CPU":
                    lane.backend==gsc::Backend::cuda?L"GPU · CUDA":L"GPU · Metal";
        status+=L"  ";
        if (!lane.active) status+=L"空闲";
        else {
            using Phase=gsc::Phase;
            switch(lane.phase) {
                case Phase::scanning: status+=L"扫描";break;
                case Phase::reading: status+=L"读取";break;
                case Phase::encoding: status+=L"编码";break;
                case Phase::decoding: status+=L"解码";break;
                case Phase::verifying: status+=L"校验";break;
                case Phase::writing: status+=L"写入";break;
                case Phase::publishing: status+=L"保存";break;
            }
            status+=L" ×"+std::to_wstring(lane.active);
        }
        return {std::move(status),L"完成 "+std::to_wstring(lane.completed)+
                L"   已调度 "+std::to_wstring(lane.total)+L"  ·  "+bytes(lane.bytes),lane.active!=0};
    };
    return {format(e.cpu),format(e.gpu)};
}

Paths droppedPaths(HDROP drop){
    const auto count=DragQueryFileW(drop,0xffffffff,nullptr,0);
    Paths paths;
    for(UINT i=0;i<count;++i){
        UINT n=DragQueryFileW(drop,i,nullptr,0);
        Text p(n+1,0);
        p.resize(DragQueryFileW(drop,i,p.data(),n+1));
        if(!p.empty())paths.emplace_back(p);
    }
    return paths;
}
class DropTarget final : public IDropTarget {
    ULONG refs=1;
    bool files=false;
    std::function<bool(bool)> highlight;
    std::function<void(Paths)> accept;
    FORMATETC format{CF_HDROP,nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};
public:
    DropTarget(std::function<bool(bool)> signal,std::function<void(Paths)> receive)
        :highlight(std::move(signal)),accept(std::move(receive)){}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** object) override {
        if(!object)return E_POINTER;
        *object=nullptr;
        if(id!=IID_IUnknown&&id!=IID_IDropTarget)return E_NOINTERFACE;
        *object=static_cast<IDropTarget*>(this);AddRef();return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override{return ++refs;}
    ULONG STDMETHODCALLTYPE Release() override{
        auto n=--refs;
        if(!n)delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* obj,DWORD,POINTL,DWORD* effect) override{
        files=obj->QueryGetData(&format)==S_OK && highlight(true);
        *effect=files?DROPEFFECT_COPY:DROPEFFECT_NONE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD,POINTL,DWORD* effect) override{
        *effect=files?DROPEFFECT_COPY:DROPEFFECT_NONE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override{highlight(false);files=false;return S_OK;}
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* obj,DWORD,POINTL,DWORD* effect) override{
        highlight(false);
        *effect=DROPEFFECT_NONE;
        STGMEDIUM medium{};
        if(!files || FAILED(obj->GetData(&format,&medium)))return S_OK;
        files=false;
        HRESULT hr=S_OK;
        try{
            accept(droppedPaths(HDROP(medium.hGlobal)));
            *effect=DROPEFFECT_COPY;
        }catch(...){hr=E_FAIL;}
        ReleaseStgMedium(&medium);
        return hr;
    }
};
LRESULT CALLBACK editProc(HWND edit,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR){
    if(msg==WM_KEYDOWN && (wp==VK_ESCAPE || wp==VK_RETURN)){
        if(wp==VK_ESCAPE) SendMessageW(GetParent(edit),WM_COMMAND,Search,0);
        else SetFocus(GetParent(edit));
        return 0;
    }
    return DefSubclassProc(edit,msg,wp,lp);
}
Color systemColor(int key){
    auto c=GetSysColor(key);
    return D2D1::ColorF(GetRValue(c)/255.f,GetGValue(c)/255.f,GetBValue(c)/255.f);
}
bool setting(const wchar_t* name,bool fallback){
    DWORD value=0, size=sizeof value;
    return RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                        name,RRF_RT_REG_DWORD,nullptr,&value,&size)==ERROR_SUCCESS?value!=0:fallback;
}
}

App::~App(){
    if(font)DeleteObject(font);
    if(barBrush)DeleteObject(barBrush);
    if(pressure)CloseHandle(pressure);
}
void App::theme(){
    HIGHCONTRASTW hc{sizeof(HIGHCONTRASTW),0,nullptr};
    SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof hc,&hc,0);
    contrast=(hc.dwFlags&HCF_HIGHCONTRASTON)!=0;
    dark=!setting(L"AppsUseLightTheme",true);
    BOOL enabled=FALSE;
    DwmIsCompositionEnabled(&enabled);
    glass=enabled && !contrast && setting(L"EnableTransparency",true);
    if(contrast){
        auto bg=systemColor(COLOR_WINDOW),text=systemColor(COLOR_WINDOWTEXT);
        auto highlight=systemColor(COLOR_HIGHLIGHT),on=systemColor(COLOR_HIGHLIGHTTEXT);
        colors={bg,bg,bg,bg,text,text,text,highlight,highlight,on,bg,bg,bg,bg};
    } else if(dark){
        colors={rgb(0x1e2025),rgb(0x272a31),rgb(0x263747),rgb(0x1e333f),rgb(0xf2f4fa),rgb(0xb7beca),
                rgb(0x424850),rgb(0x57a4ff),rgb(0x116cda),rgb(0xffffff),rgb(0x24476b),rgb(0x225889),
                rgb(0x2d3744),rgb(0x343942)};
    } else {
        colors={rgb(0xfdfdfe),rgb(0xf9fafc),rgb(0xdceaf8),rgb(0xc8e7f3),rgb(0x232730),rgb(0x535862),
                rgb(0xdde2e9),rgb(0x0171fc),rgb(0x006aee),rgb(0xffffff),rgb(0xd3e7fc),rgb(0xabd1fa),
                rgb(0xe2e9f3),rgb(0xffffff)};
    }
    BOOL useDark=dark;
    DwmSetWindowAttribute(window,20,&useDark,sizeof useDark);
    DWORD backdrop=glass?2:1;
    DwmSetWindowAttribute(window,38,&backdrop,sizeof backdrop);
    if(barBrush)DeleteObject(barBrush);
    barBrush=CreateSolidBrush(contrast?GetSysColor(COLOR_WINDOW):dark?RGB(39,42,49):RGB(249,250,252));
    redraw();
}
void App::controls(){
    auto instance=GetModuleHandleW(nullptr);
    auto create=[&](const wchar_t* type,int id,DWORD flags,const wchar_t* text=L""){
        HWND result=CreateWindowExW(0,type,text,WS_CHILD|flags,0,0,1,1,window,HMENU(INT_PTR(id)),instance,nullptr);
        gsc::check(result!=nullptr,"Cannot create Windows control");
        return result;
    };
    status=create(WC_STATICW,501,SS_LEFT);
    progress=create(PROGRESS_CLASSW,502,PBS_SMOOTH);
    SendMessageW(progress,PBM_SETRANGE32,0,100);
    search=create(WC_EDITW,503,ES_AUTOHSCROLL|WS_TABSTOP);
    SendMessageW(search,EM_SETCUEBANNER,TRUE,LPARAM(L"搜索当前文件夹"));
    SendMessageW(search,EM_SETLIMITTEXT,255,0);
    SetWindowSubclass(search,editProc,1,0);
    tooltip=CreateWindowExW(WS_EX_TOPMOST,TOOLTIPS_CLASSW,nullptr,WS_POPUP|TTS_ALWAYSTIP|TTS_NOPREFIX,
                            0,0,0,0,window,nullptr,instance,nullptr);
    TOOLINFOW tool{}; tool.cbSize=sizeof tool;
    tool.hwnd=window;tool.uFlags=TTF_IDISHWND|TTF_SUBCLASS;tool.uId=UINT_PTR(window);
    tool.lpszText=const_cast<wchar_t*>(L"");
    SendMessageW(tooltip,TTM_ADDTOOLW,0,LPARAM(&tool));
    SendMessageW(tooltip,TTM_SETMAXTIPWIDTH,0,560);
    pressure=CreateMemoryResourceNotification(LowMemoryResourceNotification);
    auto drop=new DropTarget([this](bool over){
        dragging=over&&!blocking();
        redraw();
        return dragging;
    },[this](Paths items){if(!blocking())load(std::move(items),encode()||page==Page::create);});
    if(FAILED(RegisterDragDrop(window,drop))) DragAcceptFiles(window,TRUE);
    drop->Release();
    SetTimer(window,1,33,nullptr);
}
void App::setTip(Text value){
    if(tip==value)return;
    tip=std::move(value);
    TOOLINFOW tool{}; tool.cbSize=sizeof tool;
    tool.hwnd=window;tool.uFlags=TTF_IDISHWND|TTF_SUBCLASS;tool.uId=UINT_PTR(window);
    tool.lpszText=tip.data();
    SendMessageW(tooltip,TTM_UPDATETIPTEXTW,0,LPARAM(&tool));
}
void App::resize(){
    if(!status)return;
    RECT rc{};GetClientRect(window,&rc);
    dpi=GetDpiForWindow(window);
    scale=dpi/96.f;
    w=rc.right/scale;h=rc.bottom/scale;
    if(w<1 || h<1)return;
    HFONT old=font;
    font=CreateFontW(-int(14*scale),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
                     OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
    SendMessageW(search,WM_SETFONT,WPARAM(font),TRUE);
    if(old)DeleteObject(old);
    adjustControls();redraw();
}
void App::adjustControls(){
    if(!search)return;
    float want=!previewing && !single() && page!=Page::home && page!=Page::image && showSide && w>=670?160.f:0.f;
    if(want!=side){
        side=want;
        MARGINS m{LONG(side*scale),0,0,0};
        DwmExtendFrameIntoClientArea(window,&m);
    }
    const bool edit=filtering&&archive()&&!previewing&&!busy();
    if(edit){
        float left=side+(w-side<460?12.f:88.f);
        float right=w-(w-side<460?172.f:212.f);
        MoveWindow(search,int(left*scale),int(14*scale),int(std::max(48.f,right-left)*scale),int(22*scale),TRUE);
    }
    ShowWindow(search,edit?SW_SHOWNA:SW_HIDE);
    if(busy()){
        const float x=previewing?24.f:side+16;
        MoveWindow(progress,int(x*scale),int((h-16)*scale),int(std::max(60.f,w-x-100)*scale),std::max(5,int(6*scale)),TRUE);
    }
}
// UI duration follows the submitted ticket, independently of backend callbacks.
// A timer tick may change the caption, never the progress position.
void App::updateElapsed(bool progressChanged){
    const auto now=Clock::now();
    if (busy() && clockTicket!=ticket) {
        clockTicket=ticket;
        clockJob=job;
        started=now;
        shownTenths=-1;
    }
    wchar_t text[64]{};
    if (busy()) {
        auto tenths=std::chrono::duration_cast<std::chrono::milliseconds>(now-started).count()/100;
        if (!progressChanged && shownTenths==tenths) return;
        shownTenths=tenths;
        std::swprintf(text,64,L"已用 %02lld:%02lld.%lld",shownTenths/600,shownTenths/10%60,shownTenths%10);
        elapsed=text;
    } else if (clockJob!=Work::idle) {
        // Successful browsing and automatic previews keep their quiet idle state.
        elapsed.clear();
        if (clockJob==Work::save || clockJob==Work::verify || failed || message==L"已取消") {
            const long long tenths=std::chrono::duration_cast<std::chrono::milliseconds>(now-started+50ms).count()/100;
            std::swprintf(text,64,L"  ·  耗时 %lld.%lld 秒",tenths/10,tenths%10);
            elapsed=text;
            setMessage(message+elapsed,failed);
        }
        clockJob=Work::idle;
    }
    Text caption=L"任务进度";
    if (busy()) caption+=L"   "+elapsed;
    for (const auto& line:lanes) if (!line.status.empty())
        caption+=L"   "+line.status+L"   "+line.details;
    if (caption!=progressCaption) {
        progressCaption=std::move(caption);
        SetWindowTextW(progress,progressCaption.c_str());
        redraw(); // activity can change without advancing the overall meter
    }
}
void App::syncProgress(){
    adjustControls();
    const bool show=busy();
    lanes=show && !stopping && event ? workLines(*event,0) : std::array<WorkLine,2>{};
    updateElapsed(true);
    const bool spin=show && (!event || !event->determinate);
    if(marquee!=spin){
        marquee=spin;
        auto s=GetWindowLongPtrW(progress,GWL_STYLE);
        SetWindowLongPtrW(progress,GWL_STYLE,spin?s|PBS_MARQUEE:s&~LONG_PTR(PBS_MARQUEE));
        // The themed progress bar animates toward a value long after
        // another batch has finished. Use its synchronous native renderer
        // for determinate progress so the bar and label show one event.
        SetWindowTheme(progress,spin?nullptr:L"",spin?nullptr:L"");
        SendMessageW(progress,PBM_SETBARCOLOR,0,contrast?GetSysColor(COLOR_HIGHLIGHT):RGB(1,113,252));
        SendMessageW(progress,PBM_SETBKCOLOR,0,contrast?GetSysColor(COLOR_WINDOW):dark?RGB(66,72,80):RGB(221,226,233));
        SendMessageW(progress,PBM_SETMARQUEE,spin,26);
        progressValue=-1;
    }
    if(event && event->determinate && int(event->percent)!=progressValue){
        progressValue=int(event->percent);
        SendMessageW(progress,PBM_SETPOS,WPARAM(progressValue),0);
    }
    if(!show && (!event||event->state!=gsc::TaskState::succeeded)){
        SendMessageW(progress,PBM_SETPOS,0,0);progressValue=-1;
    }
    ShowWindow(progress,show?SW_SHOWNA:SW_HIDE);
}
void App::onKey(UINT key){
    touched=Clock::now();
    bool ctrl=(GetKeyState(VK_CONTROL)&0x8000)!=0;
    if(key==VK_ESCAPE){
        if (busy() && job!=Work::image)command(Cancel);
        else if(previewing)command(LeavePreview);
        else if(filtering)command(Search);
        else if(review)command(EndReview);
        else if(busy())command(Cancel);
        else {keyboard=-1;redraw();}
        return;
    }
    if(ctrl){
        switch(key){
            case 'O':command(Open);return;
            case 'N':command(NewArchive);return;
            case 'E':command(NewImages);return;
            case 'F':command(Search);return;
            case 'A':command(SelectAll);return;
            case 'I':command(Information);return;
            case 'V':command(Verify);return;
            case 'W':command(CloseDoc);return;
            case 'S':command(Primary);return;
            case 'B':command(Sidebar);return;
        }
    }
    if(key==VK_TAB && !hits.empty()){
        int n=int(hits.size());
        keyboard=(GetKeyState(VK_SHIFT)&0x8000)?(keyboard<1?n-1:keyboard-1):(keyboard+1)%n;
        if(keyboard>=0 && keyboard<n) setTip(hits[keyboard].tip);
        redraw();return;
    }
    if((key==VK_RETURN || key==VK_SPACE) && keyboard>=0 && keyboard<int(hits.size())){
        auto hit=hits[keyboard];keyboard=-1;command(hit.command,hit.id);return;
    }
    keyboard=-1;
    if(blocking())return;
    if(key==VK_APPS || key==VK_F10){menu(Popup::main,w-36,48);return;}
    if(previewing) {
        switch(key){
            case VK_LEFT:case VK_UP:command(Previous);break;
            case VK_RIGHT:case VK_DOWN:command(Next);break;
            case VK_SPACE: command(LeavePreview);break;
            case VK_OEM_PLUS:case VK_ADD: command(ZoomIn);break;
            case VK_OEM_MINUS:case VK_SUBTRACT:command(ZoomOut);break;
            case '0': command(Fit);break;
            case '1': command(OneToOne);break;
        }
        return;
    }
    switch(key){
        case VK_RETURN:command(Enter);return;
        case VK_SPACE:command(Preview);return;
        case VK_BACK:command(ToParent);return;
        case VK_DELETE:command(Remove);return;
        case VK_HOME:focusAt(0);return;
        case VK_END:focusAt(SIZE_MAX);return;
        case VK_INSERT:command(Toggle);return;
        case VK_F5:command(Verify);return;
    }
    if(key==VK_DOWN || key==VK_UP || key==VK_LEFT || key==VK_RIGHT ||
       key==VK_NEXT || key==VK_PRIOR){
        int step=key==VK_LEFT || key==VK_RIGHT?1:columns;
        if(key==VK_NEXT || key==VK_PRIOR)step*=std::max(1,int((h-116)/cellHeight));
        if(key==VK_UP || key==VK_LEFT || key==VK_PRIOR)step=-step;
        focusAt(size_t(std::max(0,int(focus)+step)));
    }
}
void App::click(float x,float y,bool twice){
    int i=findHit(x,y);
    if(i<0){if(previewing&&twice)command(zoom?Fit:OneToOne);return;}
    const auto target=hits[i];
    if (!twice) command(target.command,target.id);
    else if(target.command==FileRow && archive()){
        command(FileRow,target.id);
        command(Enter);
    }
}
void App::move(float x,float y){
    touched=Clock::now();
    if(panning){
        panX=x-panStartX;panY=y-panStartY;
        redraw();return;
    }
    int i=findHit(x,y);
    if(i!=hover){
        hover=i;
        redraw();
    }
    setTip(i>=0?hits[i].tip:y>=h-36 && !previewing?message:Text{});
    TRACKMOUSEEVENT track{sizeof track,TME_LEAVE,window,0};
    TrackMouseEvent(&track);
}
void App::wheel(float x,float,int delta){
    if(previewing)zoomTo(actualScale*std::pow(1.15f,delta/120.f));
    else if(x<side)navScroll=std::clamp(navScroll-delta*.7f,0.f,maxNav);
    else scroll=std::clamp(scroll-delta*.8f,0.f,maxScroll);
    hover=-1;
    redraw();
}

LRESULT App::handle(UINT msg,WPARAM wp,LPARAM lp){
    const float x=GET_X_LPARAM(lp)/scale, y=GET_Y_LPARAM(lp)/scale;
    switch(msg){
        case WM_CREATE: controls();theme();resize();setMessage();return 0;
        case WM_GETOBJECT:
            if(LONG(lp)==LONG(OBJID_CLIENT))
                return accessibility.object(window,wp,lp,hits,scale,keyboard,
                    [this](int cmd,size_t id){command(cmd,id);});
            break;
        case WM_GETMINMAXINFO:{
            auto limits=reinterpret_cast<MINMAXINFO*>(lp);
            limits->ptMinTrackSize={LONG(468*scale),LONG(370*scale)};
            return 0;
        }
        case WM_DPICHANGED:{
            auto r=reinterpret_cast<const RECT*>(lp);
            SetWindowPos(window,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,
                         SWP_NOZORDER|SWP_NOACTIVATE);
            resize();return 0;
        }
        case WM_SIZE: if(wp!=SIZE_MINIMIZED)resize();return 0;
        case WM_SETTINGCHANGE:case WM_THEMECHANGED: theme();resize();return 0;
        case WM_CTLCOLOREDIT:{
            auto dc=HDC(wp);
            SetTextColor(dc,contrast?GetSysColor(COLOR_WINDOWTEXT):dark?RGB(236,242,250):RGB(35,39,48));
            SetBkColor(dc,contrast?GetSysColor(COLOR_WINDOW):dark?RGB(39,42,49):RGB(249,250,252));
            return LRESULT(barBrush);
        }
        case WM_ERASEBKGND: return 1;
        case WM_PAINT:{
            PAINTSTRUCT ps{};
            auto dc=BeginPaint(window,&ps);
            try {if(w>0&&h>0)paint(dc);}
            catch(...) {EndPaint(window,&ps);throw;}
            EndPaint(window,&ps);return 0;
        }
        case WM_PRINTCLIENT:
            if(w>0&&h>0)paint(HDC(wp));
            return 0;
        case WM_TIMER:
            if (wp==1) {
                poll();
                if (busy() && !closing) updateElapsed(false);
            }
            return 0;
        case WM_COMMAND:{
            if(LOWORD(wp)==503){
                if(HIWORD(wp)==EN_CHANGE && archive() && filtering){
                    wchar_t value[256]{};
                    GetWindowTextW(search,value,256);
                    index.filter(value);refresh();
                }
            } else command(LOWORD(wp));
            return 0;
        }
        case WM_DROPFILES:{
            HDROP drop=HDROP(wp);
            auto paths=droppedPaths(drop);
            DragFinish(drop);
            if(!blocking())load(std::move(paths),encode()||page==Page::create);
            return 0;
        }
        case WM_KEYDOWN:onKey(UINT(wp));return 0;
        case WM_SYSKEYDOWN:
            if(wp==VK_LEFT || wp==VK_RIGHT) {command(wp==VK_LEFT?Back:Forward);return 0;}
            break;
        case WM_CONTEXTMENU:{
            POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            if(!blocking()){
                if(p.x==-1 && p.y==-1)menu(Popup::main,w-36,40);
                else {
                    ScreenToClient(window,&p);
                    int at=findHit(p.x/scale,p.y/scale);
                    if(at>=0 && hits[at].command==FileRow)command(FileRow,hits[at].id);
                    menu(Popup::main,p.x/scale,p.y/scale);
                }
            }
            return 0;
        }
        case WM_XBUTTONUP:command(GET_XBUTTON_WPARAM(wp)==XBUTTON1?Back:Forward);return TRUE;
        case WM_MOUSEWHEEL:{
            POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            ScreenToClient(window,&p);
            touched=Clock::now();wheel(p.x/scale,p.y/scale,GET_WHEEL_DELTA_WPARAM(wp));return 0;
        }
        case WM_MOUSEMOVE:move(x,y);return 0;
        case WM_MOUSELEAVE:hover=-1;setTip({});redraw();return 0;
        case WM_LBUTTONDOWN:
            SetFocus(window);SetCapture(window);touched=Clock::now();
            down=findHit(x,y);keyboard=-1;
            if(previewing && down<0 && active.width){
                panning=true;panStartX=x-panX;panStartY=y-panY;
            }
            redraw();return 0;
        case WM_LBUTTONDBLCLK:click(x,y,true);return 0;
        case WM_LBUTTONUP:{
            int ix=down;
            down=-1;panning=false;
            if(GetCapture()==window)ReleaseCapture();
            if(ix>=0 && ix==findHit(x,y))click(x,y,false);
            redraw();return 0;
        }
        case WM_CAPTURECHANGED:panning=false;down=-1;return 0;
        case WM_SETCURSOR:
            if(LOWORD(lp)==HTCLIENT) {
                SetCursor(LoadCursorW(nullptr,hover>=0?IDC_HAND:panning?IDC_SIZEALL:IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_CLOSE:
            if(!worker.idle()){
                closing=true;
                worker.discard();
                resetImage();
                ShowWindow(window,SW_HIDE);
            } else DestroyWindow(window);
            return 0;
        case WM_DESTROY:
            accessibility.clear();
            RevokeDragDrop(window);
            worker.discard();
            RemovePropW(window,L"Mica.PeakDeviceBytes");
            KillTimer(window,1);
            resetImage();
            PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(window,msg,wp,lp);
}
LRESULT CALLBACK App::proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
    auto self=reinterpret_cast<App*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(msg==WM_NCCREATE){
        self=static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->window=hwnd;
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,LONG_PTR(self));
    }
    if(!self)return DefWindowProcW(hwnd,msg,wp,lp);
    try {return self->handle(msg,wp,lp);}
    catch(...){
        if(msg==WM_CREATE)return -1;
        if(msg==WM_PAINT || msg==WM_PRINTCLIENT){
            self->resetImage();
            self->previewing=false;
        }
        self->error(std::current_exception());
        return 0;
    }
}

int App::run(HINSTANCE instance,int show){
    WNDCLASSEXW wc{};
    wc.cbSize=sizeof wc;wc.lpfnWndProc=proc;wc.hInstance=instance;
    wc.lpszClassName=windowClass;wc.style=CS_DBLCLKS;
    wc.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(101));
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    gsc::check(RegisterClassExW(&wc)!=0,"Unable to register Mica Viewer");
    int argc=0;
    auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    Paths args;
    bool positional=false;
    auto initial=Page::home;
    for(int i=1;i<argc;++i){
        const Text arg=argv[i];
        if(!positional && arg==L"--"){positional=true;continue;}
        if(!positional && arg==L"--images")initial=Page::encode;
        else if(!positional && arg==L"--archive")initial=Page::create;
        else if(!positional && arg==L"--output" && i+1<argc)output=fs::absolute(Path(argv[++i]));
        else if(!positional && arg==L"--backend" && i+1<argc)backend=gsc::parseBackend(Path(argv[++i]).u8string());
        else args.emplace_back(argv[i]);
    }
    LocalFree(argv);
    UINT startDpi=GetDpiForSystem();
    RECT screen{};
    SystemParametersInfoW(SPI_GETWORKAREA,0,&screen,0);
    RECT rc{0,0,MulDiv(868,startDpi,96),MulDiv(546,startDpi,96)};
    AdjustWindowRectExForDpi(&rc,style,FALSE,WS_EX_ACCEPTFILES,startDpi);
    int cx=std::min(int(rc.right-rc.left),int(screen.right-screen.left)-16);
    int cy=std::min(int(rc.bottom-rc.top),int(screen.bottom-screen.top)-16);
    gsc::check(CreateWindowExW(WS_EX_ACCEPTFILES,windowClass,L"Mica",style,
        screen.left+(screen.right-screen.left-cx)/2,screen.top+(screen.bottom-screen.top-cy)/2,
        cx,cy,nullptr,nullptr,instance,this)!=nullptr,"Unable to open Mica Viewer");
    reset(initial);
    try {if(!args.empty())load(std::move(args));}
    catch(...){error(std::current_exception());}
    ShowWindow(window,show);
    UpdateWindow(window);
    MSG msg{};
    while(GetMessageW(&msg,nullptr,0,0)>0){
        TranslateMessage(&msg);DispatchMessageW(&msg);
    }
    return int(msg.wParam);
}
} // namespace mica::win2

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show){
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if(FAILED(OleInitialize(nullptr)))return 1;
    INITCOMMONCONTROLSEX cc{sizeof cc,ICC_STANDARD_CLASSES|ICC_PROGRESS_CLASS|ICC_WIN95_CLASSES};
    InitCommonControlsEx(&cc);
    int result=1;
    try {mica::win2::App app;result=app.run(instance,show);}
    catch(const std::exception& e) {MessageBoxW(nullptr,mica::win2::wide(e.what()).c_str(),L"Mica",MB_ICONERROR);}
    OleUninitialize();
    return result;
}
