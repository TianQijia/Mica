#include "ui.hpp"
#include "../../archive/convert.hpp"
#include <windowsx.h>
#include <sstream>

extern "C" int sh_preview(const char*,int,void (*)(int,int,const uint8_t*,const uint8_t*,void*),
                          void*,char*,size_t);

namespace mica {
namespace {
enum {Open=101,Previous,Next,Verify,Output,Minus,Plus,Fit,Actual,Codec,Device,Save};
constexpr Mode gpuModes[]={
    {L"MGD1 · GPU 逐图训练",L"gpufit"},
    {L"VIV1 · GPU 轻量训练",L"vivid"},
    {L"HUE1 · GPU 色彩拟合",L"hue"},
    {L"PYM1 · GPU 基础网络",L"gpu"},
    {L"PYF1 · GPU 并行网络",L"fastgpu"}
};
constexpr Mode cpuModes[]={
    {L"双路归档",L"archive"},{L"DIC1 · 动态字典",L"dict"},
    {L"QCH1 · 均衡回归",L"quick"},{L"QCH1 · 精细回归",L"quality"},
    {L"QCH1 · 快速回归",L"light"},{L"PRO1 · 实用强压",L"pro"},
    {L"FIT1 · 逐图拟合",L"fitted"},{L"TUR1 · 在线预测",L"turbo"},
    {L"PRI1 · 分区选优",L"prism"},{L"CHR1 · 跨通道回归",L"chroma"},
    {L"DEN1 · 预测编码",L"dense"},{L"CXM · 条件网络",L"context"},
    {L"PYF1 · CPU 并行网络",L"fastcpu"},{L"PYM1 · CPU 基础网络",L"cpu"}
};
bool shc(const Path& path){return !_wcsicmp(path.extension().c_str(),L".shc");}
bool supported(const Path& path){return shc(path)||shp::canConvert(utf8(path.native()));}
Paths siblings(const Path& path) {
    auto parent=path.parent_path();
    WIN32_FIND_DATAW info{};
    HANDLE find=FindFirstFileW((parent/L"*").c_str(),&info);
    Paths files;
    if(find!=INVALID_HANDLE_VALUE){
        do{
            if(info.dwFileAttributes&(FILE_ATTRIBUTE_HIDDEN|FILE_ATTRIBUTE_SYSTEM|
                    FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))continue;
            Path next=parent/info.cFileName;
            if(supported(next) && _wcsicmp(next.c_str(),path.c_str()))files.push_back(std::move(next));
        }while(FindNextFileW(find,&info));
        FindClose(find);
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
    HWND openBtn,previous,next,verify,output,minus,plus,fit,actual,codec,saveBtn;
    std::vector<Mode> modes;
    std::shared_ptr<Frame> frame;
    Paths files;
    size_t current=0;
    int preferredGpu=0;
    Path input,lastOutput;
    double zoom=0,offsetX=0,offsetY=0;
    POINT grab{};
    int tools=56;

    bool archive()const{return shc(input);}
    bool gpu()const{return hasGpu()&&selection(codec)>0&&size_t(selection(codec))<=std::size(gpuModes);}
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
        codec=combo(Codec);
        deviceCombo(Device);
        select(devices,int(SendMessageW(devices,CB_GETCOUNT,0,0))-1);
        modes.push_back({L"自动选优 · CPU",L"auto"});
        if(hasGpu())modes.insert(modes.end(),std::begin(gpuModes),std::end(gpuModes));
        modes.insert(modes.end(),std::begin(codecs)+1,std::end(codecs));
        modes.insert(modes.end(),std::begin(cpuModes),std::end(cpuModes));
        for(auto& m:modes)add(codec,m.label);
        select(codec,0);
        saveBtn=button(Save,L"压缩为 SHC…",true);
        report(L"用方向键浏览同一文件夹的图片，滚轮缩放，拖动平移。");
    }
    void layout()override {
        tools=compact()?44:56;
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
            place(codec,split+pad+70,top+103,field-70,300);
            place(devices,split+pad+70,top+138,field-70,180);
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
        place(devices,split+pad,top+211,field,220);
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
        }else placeholder(dc,false,busy()?L"正在读取图片":L"拖入一张图片或 SHC 文件",
                              L"按 Ctrl+O 打开文件");
        if(!files.empty()&&split>=374)text(dc,std::to_wstring(current+1)+L" / "+std::to_wstring(files.size()),
            rect(compact()?141:166,bottom-tools,split-(compact()?332:394),tools),Small,muted,DT_CENTER);
        text(dc,input.empty()?L"图片信息":input.filename().native(),rect(x,top+(compact()?4:12),field,28),Heading);
        const Text hints[]={L"支持单帧 8 位 RGB 和 RGBA 图片。",L"逐像素保存，包括全透明处的颜色。",L"SHC 不保留 EXIF 和 ICC 配置文件。"};
        for(int i=0;i<3;i++)text(dc,frame?frame->info[i]:hints[i],rect(x,top+(compact()?30:43)+i*21,field,21),Small,muted);
        fill(dc,rect(x,top+(compact()?96:116),field,1),rule);
        if(archive()){
            const int y=top+(compact()?102:132);
            text(dc,L"还原为 PNG",rect(x,y,field,26),Bold);
            text(dc,L"解码时校验颜色与透明通道。",rect(x,y+28,field,23),Body,muted);
            if(bodyHeight()>232)text(dc,L"写入前再核对 PNG 中的每个像素。",rect(x,y+54,field,23),Body,muted);
        }else{
            text(dc,L"压缩方式",rect(x,top+(compact()?105:122),field,23),Bold);
            text(dc,L"计算设备",rect(x,top+(compact()?140:186),field,23),Bold);
            const int note=top+(compact()?172:248);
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
        Args args=unpack?Args{L"unpack"}:Args{L"pack",modes.at(selection(codec)).command};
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
        if((id==Codec||id==Device)&&event==CBN_SELCHANGE){
            if(id==Codec)select(devices,gpu()?preferredGpu:int(SendMessageW(devices,CB_GETCOUNT,0,0))-1);
            else if(device()!=L"cpu")preferredGpu=selection(devices);
            else if(gpu()){
                // PYM1 and PYF1 have equivalent CPU predictors. The three
                // training modes require a GPU, so return to automatic CPU.
                Text mode=modes.at(selection(codec)).command;
                select(codec,mode==L"gpu"?int(modes.size())-1:mode==L"fastgpu"?int(modes.size())-2:0);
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
