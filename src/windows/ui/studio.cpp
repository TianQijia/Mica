#include "ui.hpp"
#include "../../archive/convert.hpp"
#include "../../image/native/scores.hpp"
#include <windowsx.h>
#include <sstream>

extern "C" int sh_preview(const char*,int,void (*)(int,int,const uint8_t*,const uint8_t*,void*),
                          void*,char*,size_t);

namespace mica {
namespace {
enum {Open=101,Previous,Next,Verify,Output,Minus,Plus,Fit,Actual,Codec,Device,Save};
// Match the stable sh_run mode IDs, independently of menu order or hardware.
struct Choice {
    Mode mode;
    int id;
    const wchar_t* brief;
    constexpr bool gpu()const{return id==0||id==5||id==17||id==18||id==19;}
    bool front()const{return id<shscores::count&&shscores::front[id];}
    Text score(int column)const{
        return id<shscores::count?std::to_wstring(shscores::points[id][column]):L"—";
    }
};
constexpr Choice choices[]={
    {{L"自动选优 · CPU",L"auto"},25,L"自动选优"},
    {{L"MGD1 · GPU 逐图训练",L"gpufit"},17,L"MGD1 GPU"},
    {{L"VIV1 · GPU 轻量训练",L"vivid"},18,L"VIV1 GPU"},
    {{L"HUE1 · GPU 色彩拟合",L"hue"},19,L"HUE1 GPU"},
    {{L"PYM1 · GPU 基础网络",L"gpu"},0,L"PYM1 GPU"},
    {{L"PYF1 · GPU 并行网络",L"fastgpu"},5,L"PYF1 GPU"},
    {codecs[1],11,L"FUS1"},{codecs[2],20,L"SPD1"},
    {codecs[3],21,L"JPEG XL e1"},{codecs[4],22,L"JPEG XL e3"},
    {codecs[5],23,L"JPEG XL e7"},{codecs[6],24,L"WebP z4"},
    {{L"双路归档",L"archive"},16,L"双路归档"},
    {{L"DIC1 · 动态字典",L"dict"},12,L"DIC1"},
    {{L"QCH1 · 均衡回归",L"quick"},13,L"QCH1 均衡"},
    {{L"QCH1 · 精细回归",L"quality"},14,L"QCH1 精细"},
    {{L"QCH1 · 快速回归",L"light"},15,L"QCH1 快速"},
    {{L"PRO1 · 实用强压",L"pro"},10,L"PRO1"},
    {{L"FIT1 · 逐图拟合",L"fitted"},8,L"FIT1"},
    {{L"TUR1 · 在线预测",L"turbo"},7,L"TUR1"},
    {{L"PRI1 · 分区选优",L"prism"},9,L"PRI1"},
    {{L"CHR1 · 跨通道回归",L"chroma"},2,L"CHR1"},
    {{L"DEN1 · 预测编码",L"dense"},3,L"DEN1"},
    {{L"CXM · 条件网络",L"context"},4,L"CXM"},
    {{L"PYF1 · CPU 并行网络",L"fastcpu"},6,L"PYF1 CPU"},
    {{L"PYM1 · CPU 基础网络",L"cpu"},1,L"PYM1 CPU"}
};
static_assert([]{
    std::array<bool,shscores::count+1> seen{};
    for(auto& choice:choices){
        if(choice.id<0||choice.id>shscores::count||seen[choice.id])return false;
        seen[choice.id]=true;
    }
    return std::size(choices)==seen.size()&&choices[0].id==shscores::count;
}());
constexpr const wchar_t* columns[]={L"省空间",L"压缩速度",L"打开速度"};
constexpr wchar_t scoreGuide[]=L"34 幅彩稿的历史参考分，FUS1 各项为 100，越高越好。打开速度按内存解码计算。\n"
    L"JPEG XL（8 线程）和 WebP（单线程）采用独立编解码器的测试结果。自动选优按图试压，没有固定分数。\n"
    L"◆ 帕累托前沿表示没有其他模式在三项上都不低于它，且至少一项更高。";
bool shc(const Path& path){return !_wcsicmp(path.extension().c_str(),L".shc");}
bool supported(const Path& path){return shc(path)||shp::canConvert(utf8(path.native()));}
Paths siblings(const Path& path) {
    auto parent=path.parent_path();
    WIN32_FIND_DATAW info{};
    struct Find {
        HANDLE h=INVALID_HANDLE_VALUE;
        ~Find(){if(h!=INVALID_HANDLE_VALUE)FindClose(h);}
    } find{FindFirstFileW((longPath(parent)/L"*").c_str(),&info)};
    Paths files;
    if(find.h!=INVALID_HANDLE_VALUE){
        do{
            if(info.dwFileAttributes&(FILE_ATTRIBUTE_HIDDEN|FILE_ATTRIBUTE_SYSTEM|FILE_ATTRIBUTE_DIRECTORY))continue;
            if((info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)&&
               IsReparseTagNameSurrogate(info.dwReserved0))continue;
            Path next=parent/info.cFileName;
            try{
                if(supported(next) && _wcsicmp(next.c_str(),path.c_str()))files.push_back(std::move(next));
            }catch(...){}
        }while(FindNextFileW(find.h,&info));
    }
    files.push_back(path);
    std::sort(files.begin(),files.end(),[](const Path& a,const Path& b){
        return StrCmpLogicalW(a.c_str(),b.c_str())<0;
    });
    return files;
}

struct Frame {
    int w=0,h=0;
    bool transparent=false;
    Text info[3];
    std::vector<uint8_t> pixels;
    // Only this transient display surface is premultiplied. The shared
    // encoder always reads straight samples from the original file.
    static void copy(int w,int h,const uint8_t* rgb,const uint8_t* alpha,void* ctx) {
        auto& out=*static_cast<Frame*>(ctx);
        out.w=w;out.h=h;out.transparent=alpha!=nullptr;
        out.pixels.resize(size_t(w)*h*4);
        auto p=out.pixels.data();
        for(size_t i=0;i<size_t(w)*h;++i){
            unsigned a=alpha?alpha[i]:255;
            *p++=uint8_t((rgb[i*3+2]*a+127)/255);
            *p++=uint8_t((rgb[i*3+1]*a+127)/255);
            *p++=uint8_t((rgb[i*3]*a+127)/255);
            *p++=uint8_t(a);
        }
    }
};
}

class Studio final:public Window {
    HWND openBtn,previous,next,verify,output,minus,plus,fit,actual,codec,saveBtn,tip=nullptr;
    std::vector<Choice> modes;
    std::shared_ptr<Frame> frame;
    Paths files;
    size_t current=0;
    int preferredGpu=0;
    Path input,lastOutput;
    double zoom=0,offsetX=0,offsetY=0;
    POINT grab{};
    int tools=56;

    bool archive()const{return shc(input);}
    bool gpu()const{return modes.at(selection(codec)).gpu();}
    void scoreMenu(){
        codec=control(WC_COMBOBOXW,L"",Codec,CBS_DROPDOWNLIST|CBS_OWNERDRAWFIXED|CBS_HASSTRINGS|WS_VSCROLL);
        SendMessageW(codec,CB_SETMINVISIBLE,10,0);
        for(auto& m:choices){
            if(m.gpu()&&!hasGpu())continue;
            modes.push_back(m);
            // Keep real strings for keyboard lookup, screen readers and WM_GETTEXT.
            Text title=m.mode.label;
            if(m.front())title+=L" ◆ 帕累托前沿";
            for(int i=0;i<3;i++)title+=L"  "+Text(columns[i])+L" "+m.score(i);
            add(codec,title.c_str());
        }
        select(codec,0);
        tip=CreateWindowExW(WS_EX_TOPMOST,TOOLTIPS_CLASSW,nullptr,
            WS_POPUP|TTS_ALWAYSTIP|TTS_NOPREFIX,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,
            hwnd,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(tip){
            TOOLINFOW info{};
            info.cbSize=sizeof(info);info.hwnd=hwnd;
            info.uFlags=TTF_IDISHWND|TTF_SUBCLASS;
            info.uId=reinterpret_cast<UINT_PTR>(codec);
            info.lpszText=const_cast<wchar_t*>(scoreGuide);
            SendMessageW(tip,TTM_SETMAXTIPWIDTH,0,px(380));
            SendMessageW(tip,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&info));
        }
    }
    void drawScore(const DRAWITEMSTRUCT& item){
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
        const int indent=closed?(m.front()?12:0):17;
        if(m.front())text(dc,L"◆",{x,r.top,x+px(16),r.bottom},Small,selected?fg:muted);
        text(dc,closed?m.brief:m.mode.label,
             {x+px(indent),r.top,right-2*gap-px(29),r.bottom},closed?Small:Body,fg);
        for(int i=0;i<3;i++){
            int end=right-(2-i)*gap;
            Text value=m.score(i);
            if(!closed&&m.id==shscores::count)value=Text(columns[i])+L"  "+value;
            text(dc,value,{end-gap,r.top,end,r.bottom},Small,fg,DT_RIGHT);
        }
        if((item.itemState&ODS_FOCUS)&&!(item.itemState&ODS_NOFOCUSRECT))DrawFocusRect(dc,&r);
    }
    void setup()override {
        openBtn=button(Open,L"打开图片…",true);
        previous=button(Previous,L"上一张");
        next=button(Next,L"下一张");
        verify=button(Verify,L"校验 SHC");
        output=button(Output,L"打开结果");
        minus=button(Minus,L"−");
        plus=button(Plus,L"+");
        fit=button(Fit,L"适应窗口");
        actual=button(Actual,L"原始尺寸");
        deviceCombo(Device);
        select(devices,int(SendMessageW(devices,CB_GETCOUNT,0,0))-1);
        scoreMenu();
        saveBtn=button(Save,L"压缩为 SHC…",true);
        report(L"用方向键浏览同一文件夹的图片，滚轮缩放，拖动平移。");
    }
    void layout()override {
        tools=compact()?44:56;
        SendMessageW(codec,CB_SETITEMHEIGHT,0,px(26));
        SendMessageW(codec,CB_SETITEMHEIGHT,WPARAM(-1),px(21));
        SendMessageW(codec,CB_SETDROPPEDWIDTH,px(452),0);
        SendMessageW(devices,CB_SETDROPPEDWIDTH,px(field),0);
        if(tip)SendMessageW(tip,TTM_SETMAXTIPWIDTH,0,px(380));
        if(compact()){
            place(openBtn,width-118,9,104,36);
            place(next,width-191,9,66,36);
            place(previous,width-264,9,66,36);
            place(verify,width-355,9,84,36);
            place(output,width-446,9,84,36);
            place(minus,12,bottom-39,32,34);
            place(plus,106,bottom-39,32,34);
            place(fit,split-188,bottom-39,84,34);
            place(actual,split-98,bottom-39,84,34);
            place(codec,split+pad,top+95,field,300);
            place(devices,split+pad+70,top+142,field-70,180);
            place(saveBtn,split+pad,bottom-46,field,35);
            return;
        }
        place(openBtn,width-142,19,120,36);
        place(next,width-230,19,78,36);
        place(previous,width-316,19,78,36);
        place(verify,width-422,19,96,36);
        place(output,width-528,19,96,36);
        place(minus,20,bottom-45,36,34);
        place(plus,124,bottom-45,36,34);
        place(fit,split-222,bottom-45,96,34);
        place(actual,split-116,bottom-45,96,34);
        place(codec,split+pad,top+147,field,320);
        place(devices,split+pad,top+222,field,220);
        place(saveBtn,split+pad,bottom-62,field,42);
    }
    void update()override {
        const bool ready=!busy()&&frame;
        enable(openBtn,!busy());
        enable(previous,!busy()&&current>0);
        enable(next,!busy()&&current+1<files.size());
        show(verify,archive());
        enable(verify,!busy()&&archive());
        show(output,!lastOutput.empty());
        enable(output,!busy());
        for(auto b:{minus,plus,fit,actual}){show(b,bool(frame));enable(b,ready);}
        show(codec,!archive());show(devices,!archive());
        enable(codec,!busy());
        enable(devices,!busy()&&gpu());
        enable(saveBtn,ready);
        SetWindowTextW(saveBtn,archive()?L"还原为 PNG…":L"压缩为 SHC…");
    }
    RECT view()const{return rect(0,top,split,bottom-top-tools);}
    double scale()const{
        if(zoom>0)return zoom;
        auto r=view();
        return std::min({4.,double(r.right-2*px(18))/frame->w,
                          double(r.bottom-r.top-2*px(18))/frame->h});
    }
    void picture(HDC dc) {
        auto r=view();
        const double z=scale(),w=frame->w*z,h=frame->h*z;
        const double dx=std::max(0.,(w-r.right)/2),dy=std::max(0.,(h-r.bottom+r.top)/2);
        offsetX=std::clamp(offsetX,-dx,dx);offsetY=std::clamp(offsetY,-dy,dy);
        const double x=std::round((r.right-w)/2+offsetX),y=std::round((r.bottom+r.top-h)/2+offsetY);
        namespace gp=Gdiplus;
        gp::Graphics g(dc);
        g.SetClip(gp::Rect(0,r.top,r.right,r.bottom-r.top));
        gp::Bitmap image(frame->w,frame->h,frame->w*4,PixelFormat32bppPARGB,frame->pixels.data());
        gp::RectF target{float(x),float(y),float(w),float(h)};
        if(frame->transparent){
            gp::HatchBrush checker(gp::HatchStyleLargeCheckerBoard,gp::Color(230,234,232),gp::Color(255,255,255));
            g.FillRectangle(&checker,target);
        }
        g.SetInterpolationMode(z>=1?gp::InterpolationModeNearestNeighbor:gp::InterpolationModeHighQualityBilinear);
        g.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
        gp::ImageAttributes attrs;attrs.SetWrapMode(gp::WrapModeTileFlipXY);
        g.DrawImage(&image,target,0,0,float(frame->w),float(frame->h),gp::UnitPixel,&attrs);
    }
    void draw(HDC dc)override {
        const int x=split+pad;
        if(frame){
            picture(dc);
            fill(dc,rect(0,bottom-tools,split,tools),paper);
            fill(dc,rect(0,bottom-tools,split,1),rule);
            text(dc,std::to_wstring(std::lround(scale()*100))+L"%",
                 rect(compact()?44:56,bottom-tools,compact()?62:68,tools),Small,ink,DT_CENTER);
            if(!files.empty()&&split>=374)text(dc,std::to_wstring(current+1)+L" / "+std::to_wstring(files.size()),
                rect(compact()?141:166,bottom-tools,split-(compact()?332:394),tools),Small,muted,DT_CENTER);
        }else placeholder(dc,false,busy()?L"正在读取图片":L"拖入一张图片或 SHC 文件",
                              L"按 Ctrl+O 打开文件");
        text(dc,input.empty()?L"图片信息":input.filename().native(),rect(x,top+(compact()?0:12),field,compact()?24:28),Heading);
        const Text hints[]={L"支持单帧 8 位 RGB 和 RGBA 图片。",L"逐像素保存，包括全透明处的颜色。",L"SHC 不保留 EXIF 和 ICC 配置文件。"};
        const int line=compact()?17:21;
        for(int i=0;i<3;i++)text(dc,frame?frame->info[i]:hints[i],rect(x,top+(compact()?24:43)+i*line,field,line),Small,muted);
        if(!compact()||archive())fill(dc,rect(x,top+(compact()?90:116),field,1),rule);
        if(archive()){
            const int y=top+(compact()?102:132);
            text(dc,L"还原为 PNG",rect(x,y,field,26),Bold);
            text(dc,L"解码时校验颜色与透明通道。",rect(x,y+28,field,23),Body,muted);
            if(bodyHeight()>232)text(dc,L"写入前再核对 PNG 中的每个像素。",rect(x,y+54,field,23),Body,muted);
        }else{
            const int heading=top+(compact()?75:122),h=compact()?20:23;
            text(dc,L"压缩方式",rect(x,heading,72,h),Bold);
            for(int i=0;i<3;i++)
                text(dc,columns[i],rect(x+field-23-(3-i)*57,heading,57,h),Small,muted,DT_RIGHT);
            text(dc,L"34 幅彩稿历史参考分 · FUS1=100 · ◆ 前沿",
                 rect(x,top+(compact()?123:176),field,19),Small,muted);
            text(dc,L"计算设备",rect(x,top+(compact()?144:198),field,23),Bold);
            const int note=top+(compact()?172:252);
            if(bodyHeight()>245)text(dc,gpu()?L"使用所选显卡计算。":L"当前压缩方式使用 CPU。",
                 rect(x,note,field,23),Small,muted);
            if(bodyHeight()>268)text(dc,!hasGpu()?L"未检测到支持的 GPU。":gpu()?L"可选择具体设备或自动分配。":L"选择带 GPU 标记的方式可启用显卡。",
                 rect(x,note+22,field,23),Small,muted);
        }
    }
    void load(Path path,bool scan=true) {
        if(!supported(path))throw std::runtime_error("请选择受支持的静态图片或 SHC 文件。");
        frame.reset();zoom=offsetX=offsetY=0;
        input=path;lastOutput.clear();
        if(scan){files.clear();current=0;}
        SetWindowTextW(hwnd,(path.filename().native()+L"  —  "+name).c_str());
        start(L"正在打开 "+path.filename().native(),[this,path,scan]{
            auto pictures=std::make_shared<Paths>();
            if(scan)*pictures=siblings(path);
            auto image=std::make_shared<Frame>();
            char summary[1024]{};
            auto rc=sh_preview(utf8(path.native()).c_str(),1,Frame::copy,image.get(),summary,sizeof(summary));
            Text message=wide(summary);
            std::wistringstream lines(message);
            for(auto& line:image->info)std::getline(lines,line);
            return [this,path,scan,pictures,image,rc,message]{
                if(scan){
                    files=std::move(*pictures);
                    current=std::find(files.begin(),files.end(),path)-files.begin();
                }
                if(rc||!image->w)report(message,message,{},true);
                else{
                    frame=image;
                    report(archive()?L"像素校验通过。按 Ctrl+S 还原为 PNG。":L"按 Ctrl+S 压缩图片。若需保留原文件，请使用 Mica Archive。",message);
                }
            };
        });
    }
    void open()override {
        Text pattern=L"*.shc";
        for(const auto& ext:shp::imageExtensions())pattern+=L";*."+wide(ext);
        auto chosen=pick(hwnd,L"打开图片或 SHC 文件",{L"图片和 SHC 文件",pattern.c_str()});
        if(!chosen.empty())load(chosen.front());
    }
    void drop(Paths paths)override {
        if(paths.size()!=1){report(L"请一次打开一张图片。",{}, {},true);return;}
        load(paths.front());
    }
    void move(int step) {
        if((step<0&&current)||(step>0&&current+1<files.size())){
            current=size_t(ptrdiff_t(current)+step);
            load(files[current],false);
        }
    }
    void convert() {
        if(!frame)return;
        const bool unpack=archive();
        auto dest=save(hwnd,unpack?L"还原为 PNG":L"压缩为 SHC",
            unpack?COMDLG_FILTERSPEC{L"PNG 图片",L"*.png"}:COMDLG_FILTERSPEC{L"SHC 图片",L"*.shc"},
            unpack?L"png":L"shc",input.parent_path()/(input.stem().native()+(unpack?L"-还原.png":L".shc")));
        if(dest.empty())return;
        Args args=unpack?Args{L"unpack"}:Args{L"pack",modes.at(selection(codec)).mode.command};
        args.push_back(input.native());args.push_back(dest.native());
        const auto processor=unpack||!gpu()?L"cpu":device();
        start(unpack?L"正在还原并校验 PNG…":L"正在压缩并回读校验…",[this,dest,args,processor]{
            auto summary=command(L"shc.exe",args,processor);
            return [this,dest,summary]{
                lastOutput=dest;
                report(L"已保存并通过像素校验   "+dest.filename().native(),summary,dest);
            };
        });
    }
    void action(int id,int event)override {
        if(id==Codec&&event==CBN_DROPDOWN){
            // Native combos scroll the selected row to the top on open.
            // Keep the column labels visible whenever the selection fits.
            if(selection(codec)<10)PostMessageW(codec,CB_SETTOPINDEX,0,0);
            return;
        }
        if((id==Codec||id==Device)&&event==CBN_SELCHANGE){
            if(id==Codec)select(devices,gpu()?preferredGpu:int(SendMessageW(devices,CB_GETCOUNT,0,0))-1);
            else if(device()!=L"cpu")preferredGpu=selection(devices);
            else if(gpu()){
                // PYM1 and PYF1 have equivalent CPU predictors. The three
                // training modes require a GPU, so return to automatic CPU.
                const int id=modes.at(selection(codec)).id;
                const int target=id==0?1:id==5?6:shscores::count;
                for(size_t i=0;i<modes.size();i++)if(modes[i].id==target)select(codec,int(i));
            }
            refresh();return;
        }
        switch(id){
        case Open:open();break;
        case Previous:move(-1);break;
        case Next:move(1);break;
        case Output:if(!lastOutput.empty())load(lastOutput);break;
        case Save:convert();break;
        case Verify:
            if(!archive())break;
            start(L"正在校验像素…",[this,src=input.native()]{
                auto summary=command(L"shc.exe",{L"verify",src},L"cpu");
                return [this,summary]{report(L"码流和全部像素校验通过。",summary);};
            });
            break;
        case Fit:case Actual:case Plus:case Minus:
            if(frame){
                zoom=id==Fit?0:id==Actual?1:std::clamp(scale()*(id==Plus?1.25:.8),.005,32.);
                offsetX=offsetY=0;
                InvalidateRect(hwnd,nullptr,FALSE);
            }
            break;
        }
    }
    bool key(unsigned k,bool ctrl)override {
        if(ctrl&&k=='S'){convert();return true;}
        if(GetFocus()==codec||GetFocus()==devices)return false;
        if(!ctrl&&(k==VK_LEFT||k==VK_RIGHT||k==VK_UP||k==VK_DOWN)){
            move(k==VK_LEFT||k==VK_UP?-1:1);return true;
        }
        return false;
    }
    bool message(UINT msg,WPARAM wp,LPARAM lp)override {
        if(msg==WM_DRAWITEM&&wp==Codec){
            drawScore(*reinterpret_cast<DRAWITEMSTRUCT*>(lp));return true;
        }
        if(msg==WM_LBUTTONUP&&GetCapture()==hwnd){ReleaseCapture();return true;}
        if(!frame||busy())return false;
        auto r=view();
        POINT pt{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
        if(msg==WM_MOUSEWHEEL)ScreenToClient(hwnd,&pt);
        if(msg==WM_MOUSEMOVE&&GetCapture()==hwnd){
            offsetX+=pt.x-grab.x;offsetY+=pt.y-grab.y;grab=pt;
            InvalidateRect(hwnd,&r,FALSE);return true;
        }
        if(!PtInRect(&r,pt))return false;
        if(msg==WM_LBUTTONDOWN){SetFocus(hwnd);grab=pt;SetCapture(hwnd);return true;}
        if(msg==WM_LBUTTONDBLCLK){action(zoom==1?Fit:Actual,0);return true;}
        if(msg==WM_MOUSEWHEEL){
            const double old=scale(),step=GET_WHEEL_DELTA_WPARAM(wp)/120.;
            zoom=std::clamp(old*std::pow(1.2,step),.005,32.);
            const double k=zoom/old;
            offsetX=offsetX*k+(pt.x-r.right/2.)*(1-k);
            offsetY=offsetY*k+(pt.y-(r.bottom+r.top)/2.)*(1-k);
            InvalidateRect(hwnd,nullptr,FALSE);return true;
        }
        return false;
    }
public:
    Studio():Window(L"Mica Studio",L"图像浏览与无损压缩"){}
};
}

int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int show) {
    return mica::Studio{}.run(show);
}
