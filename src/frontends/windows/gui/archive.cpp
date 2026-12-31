#include "ui.hpp"
#include "../../../engine/archive/container/jobs.hpp"
#include <charconv>
#include <set>

namespace mica {
namespace {
enum {Open=201,Files,Folders,Method,Budget,Codec,Device,GpuZstd,Search,Selection,Clear,
      Entries,Verify,Optimize,Save,Jobs,Independent};
constexpr COMDLG_FILTERSPEC packs{L"Mica 归档",L"*.shpack"},allFiles{L"所有文件",L"*.*"};

struct Row {
    Text path,method;
    uint64_t size=0,stored=0;
    bool folder=false;
};
struct Contents {
    Path archive;
    std::vector<Row> rows;
    uint64_t original=0,packed=0;
    bool loaded()const{return !archive.empty();}
    Text stats()const{
        if(!loaded())return L"文件夹将包含所有子目录。保存时会跳过 .DS_Store。";
        Text change;
        if(original){
            const double pct=100.*packed/original-100;
            wchar_t part[64]{};
            std::swprintf(part,std::size(part),L"   ·   %ls %.1f%%",pct>0?L"增加":L"节省",std::abs(pct));
            change=part;
        }
        return std::to_wstring(rows.size())+L" 项   ·   "+bytes(original)+L"  →  "+bytes(packed)+change;
    }
};
Text storage(Text kind) {
    if(kind==L"dir")return L"文件夹";
    if(kind==L"store")return L"原样存储";
    if(kind==L"alias")return L"重复引用";
    if(kind==L"zstd")return L"Zstandard";
    if(kind==L"layers")return L"图层合成";
    if(kind==L"tiles")return L"跨图词典";
    if(kind==L"SHC-JGR1")return L"JPEG 九宫格";
    if(kind==L"SHC-JPG1")return L"JPEG 系数";
    if(kind==L"SHC-SHC1")return L"SHC1 · CXM";
    return kind;
}
// Consume only shpack's machine listing. The CLI owns all archive parsing,
// reconstruction, checksums and validation of entry names.
struct Fields {
    std::string_view line;
    std::string_view take() {
        const auto i=line.find('\t');
        const auto token=line.substr(0,i);
        line=i==line.npos?std::string_view{}:line.substr(i+1);
        return token;
    }
    uint64_t number() {
        auto s=take();
        if(s.empty())throw std::runtime_error("归档清单字段不完整。");
        uint64_t n=0;
        const auto end=s.data()+s.size();
        auto result=std::from_chars(s.data(),end,n);
        if(result.ec!=std::errc{}||result.ptr!=end)throw std::runtime_error("归档清单字段不完整。");
        return n;
    }
    Row entry() {
        Row row;
        row.size=number();row.stored=number();
        auto kind=wide(take()),codec=wide(take());
        auto effort=number(),w=number(),h=number();
        row.folder=kind==L"dir";
        row.method=storage(kind);
        if(!codec.empty()&&kind.find(codec)==Text::npos)row.method+=L" · "+codec;
        if(effort)row.method+=L" e"+std::to_wstring(effort);
        if(w&&h)row.method+=L" · "+std::to_wstring(w)+L" × "+std::to_wstring(h);
        row.path=wide(line);
        if(row.path.empty())throw std::runtime_error("归档清单缺少文件名。");
        return row;
    }
};
Path destination(const Path& folder,const Path& archive) {
    const Text base=archive.stem().native()+L"-还原";
    for(int i=1;i<10000;i++){
        const Path path=folder/(i==1?base:base+L" ("+std::to_wstring(i)+L")");
        if(pathMissing(path))return path;
    }
    throw std::runtime_error("未找到可用的解压目录名，请另选位置。");
}
struct PathLess {
    bool operator()(const Text& a,const Text& b)const{
        return CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_LESS_THAN;
    }
};
}

class Archive final:public Window {
    HWND openBtn,filesBtn,foldersBtn,method,budget,gpuZstd,search,selectionBtn,
         clear,list,verify,optimize,saveBtn,jobsBox,independent;
    Text jobCount()const {
        const int n=selection(jobsBox);
        return std::to_wstring(n>0?unsigned(n):shjobs::automatic());
    }
    bool canSplit()const{return !loaded()&&selection(method)==Smart;}
    bool splitCPU()const{
        return canSplit()&&SendMessageW(independent,BM_GETCHECK,0,0)==BST_CHECKED;
    }
    Contents contents;
    std::vector<size_t> visible;
    bool loaded()const{return contents.loaded();}
    bool empty()const{return !loaded()&&contents.rows.empty();}
    enum PackMode {Fast, Smart, Maximum};
    bool maximum()const{return selection(method)==Maximum;}
    bool fast()const{return selection(method)==Fast;}
    bool gpuBlocks()const{return SendMessageW(gpuZstd,BM_GETCHECK,0,0)==BST_CHECKED;}
    bool fastCpu()const{return fast()&&!gpuBlocks();}
    int deviceTop()const{return top+(compact()?(fast()?76:88):167);}
    const wchar_t* deviceRole()const {
        if(fast())return L"试压设备";
        if(selectedMode().trained())return L"训练设备";
        if(selectedMode().gpu())return L"网络设备";
        return selection(codec)==0?L"计算设备":L"辅助设备";
    }
    const wchar_t* deviceHint()const {
        if(splitCPU())return L"独立 CPU 打包，不使用跨图引用。";
        if(fast())return gpuBlocks()?L"GPU 仅试压普通数据块。":L"快速模式按普通文件存储。";
        if(device()==L"cpu")return L"当前所有操作使用 CPU。";
        if(selectedMode().trained())return L"GPU 逐图训练，CPU 编码和解码。";
        if(selectedMode().gpu())return L"GPU 运行网络，支持 CPU 解码。";
        if(selection(codec)==0)return maximum()?L"符合条件的图片可用 GPU 训练。":L"HUE1、VIV1 用 GPU 训练，CPU 解码。";
        return gpuBlocks()?L"GPU 仅辅助跨图差值和数据块试压。":L"GPU 仅可辅助跨图差值。";
    }
    int selected()const{return ListView_GetNextItem(list,-1,LVNI_SELECTED);}

    void setup()override {
        openBtn=button(Open,L"打开归档…",true);
        filesBtn=button(Files,L"添加文件…");
        foldersBtn=button(Folders,L"添加文件夹…");
        search=control(WC_EDITW,L"",Search,ES_AUTOHSCROLL,WS_EX_CLIENTEDGE);
        SendMessageW(search,EM_SETCUEBANNER,TRUE,LPARAM(L"搜索路径    Ctrl+F"));
        selectionBtn=button(Selection,L"提取此项…");
        clear=button(Clear,L"清空列表");
        list=control(WC_LISTVIEWW,L"",Entries,LVS_REPORT|LVS_OWNERDATA|LVS_SINGLESEL|
                     LVS_NOSORTHEADER|LVS_SHOWSELALWAYS);
        ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER|LVS_EX_LABELTIP);
        const wchar_t* columns[]={L"路径",L"存储方式",L"原始大小",L"存储大小"};
        for(int i=0;i<4;i++){
            LVCOLUMNW col{};
            col.mask=LVCF_FMT|LVCF_TEXT;
            col.fmt=i>1?LVCFMT_RIGHT:LVCFMT_LEFT;
            col.pszText=const_cast<wchar_t*>(columns[i]);
            ListView_InsertColumn(list,i,&col);
        }
        method=combo(Method);
        for(auto label:shmode::presets)add(method,wide(label).c_str());
        select(method,Smart);
        budget=control(WC_EDITW,L"60",Budget,ES_NUMBER|ES_RIGHT,WS_EX_CLIENTEDGE);
        SendMessageW(budget,EM_SETLIMITTEXT,5,0);
        deviceCombo(Device);
        scoreMenu(Codec);
        jobsBox=combo(Jobs);
        add(jobsBox,L"并发 自动");
        for(unsigned n=1;n<=shjobs::limit;++n)add(jobsBox,(L"并发 "+std::to_wstring(n)).c_str());
        select(jobsBox,0);
        independent=control(L"BUTTON",L"独立 CPU",Independent,BS_AUTOCHECKBOX);
        gpuZstd=control(L"BUTTON",L"GPU 试压 Zstd",GpuZstd,BS_AUTOCHECKBOX);
        verify=button(Verify,L"校验归档");
        optimize=button(Optimize,L"优化另存…");
        saveBtn=button(Save,L"保存归档…",true);
        report(L"添加文件或文件夹后可打包。拖入单个 .shpack 文件可查看内容。");
    }
    void layout()override {
        layoutScores();
        const int row=(top-36)/2;
        place(openBtn,width-142,row,120,36);
        place(foldersBtn,width-272,row,120,36);
        place(filesBtn,width-388,row,106,36);
        const int x=split+pad;
        place(jobsBox,x+field-105,compact()?deviceTop()+30:top+204,105,300);
        place(independent,x+field-102,top+(compact()?9:44),102,24);
        if(compact()){
            place(method,x+70,top+8,maximum()?95:canSplit()?field-176:field-70,200);
            place(budget,x+174,top+8,64,27);
            // Leave the score headings visible when the list scrolls down.
            // Even the minimum 320 DIP window must fit the verify buttons.
            place(codec,x,top+57,field,290);
            place(devices,x+70,deviceTop(),field-70,200);
            place(gpuZstd,x,deviceTop()+30,field-110,24);
            place(verify,x,bottom-74,132,26);
            place(optimize,x+142,bottom-74,132,26);
            place(saveBtn,x,bottom-43,field,34);
            place(search,14,top+60,split-(loaded()?131:219),28);
            place(selectionBtn,split-(loaded()?109:197),top+59,95,30);
            place(clear,split-95,top+59,81,30);
            place(list,0,top+98,split,bodyHeight()-98);
        }else{
            place(method,x,top+43,maximum()?126:canSplit()?field-110:field,240);
            place(budget,x+144,top+43,70,27);
            place(codec,x,top+105,field,270);
            place(devices,x,deviceTop(),field,230);
            place(gpuZstd,x,top+205,field-110,26);
            place(verify,x,bottom-105,126,34);
            place(optimize,x+136,bottom-105,126,34);
            place(saveBtn,x,bottom-62,field,42);
            place(search,22,top+85,split-(loaded()?165:267),30);
            place(selectionBtn,split-(loaded()?130:232),top+83,108,34);
            place(clear,split-124,top+83,102,34);
            place(list,0,top+130,split,bodyHeight()-130);
        }
        const int size=std::clamp(split/5,88,138),storage=split<450?96:std::min(242,split*3/10);
        ListView_SetColumnWidth(list,0,px(split-2*size-storage-25));
        ListView_SetColumnWidth(list,1,px(storage));
        ListView_SetColumnWidth(list,2,px(size));
        ListView_SetColumnWidth(list,3,px(size));
        SendMessageW(method,CB_SETDROPPEDWIDTH,px(field),0);
        SendMessageW(jobsBox,CB_SETDROPPEDWIDTH,px(128),0);
    }
    void update()override {
        for(auto item:{openBtn,filesBtn,foldersBtn,method,budget,verify,optimize,clear,search,list})enable(item,!busy());
        for(auto item:{search,selectionBtn,list})show(item,!empty());
        show(clear,!empty()&&!loaded());
        show(budget,maximum());
        show(verify,loaded());show(optimize,loaded());
        // Keep the user's normal choices, but never display an inactive GPU
        // or pixel codec as part of a fast pack.
        show(independent,canSplit());
        enable(independent,!busy()&&canSplit());
        enable(jobsBox,!busy());
        show(codec,!fast());
        show(devices,!fastCpu());
        enable(devices,!busy()&&hasGpu()&&!fastCpu());
        enable(codec,!busy()&&!fast());
        enable(gpuZstd,!busy()&&hasGpu()&&(fast()||device()!=L"cpu"));
#ifndef SHP_ZSTD_D3D11
        show(gpuZstd,false);
#endif
        SetWindowTextW(saveBtn,loaded()?L"全部解压…":L"保存归档…");
        SetWindowTextW(selectionBtn,loaded()?L"提取此项…":L"移除选中");
        enable(saveBtn,!busy()&&!empty());
        enable(selectionBtn,!busy()&&selected()>=0);
    }
    void draw(HDC dc)override {
        if(empty())placeholder(dc,true,busy()?L"正在读取文件":L"拖入文件或文件夹",L"也可以拖入 .shpack 查看归档内容");
        else{
            int index=selected();
            const bool detail=loaded()&&split>=460&&size_t(index)<visible.size();
            const int left=compact()?14:22,y=top+(compact()?5:14);
            text(dc,loaded()?contents.archive.filename().native():L"待打包   ·   "+
                 std::to_wstring(contents.rows.size())+L" 项",rect(left,y,split-(detail?298:2*left),31),Heading);
            if(detail)text(dc,contents.rows[visible[index]].method,rect(split-264,y,242,31),Small,muted,DT_RIGHT);
            text(dc,contents.stats(),rect(left,top+(compact()?32:47),split-left*2,23),compact()?Small:Body,muted);
        }
        const int x=split+pad;
        text(dc,loaded()?L"优化方式":L"打包方式",rect(x,top+(compact()?10:16),field,24),Bold);
        if(maximum())text(dc,L"秒",rect(x+(compact()?245:222),top+(compact()?10:44),24,24));
        if(fast())text(dc,L"像素编码",rect(x,top+(compact()?44:79),field,24),Bold);
        else scoreHeader(dc,L"像素编码",top+(compact()?37:79),compact()?20:24);
        text(dc,deviceRole(),rect(x,deviceTop()+(compact()?2:-26),field,24),Bold);
        if(fast()){
            const int indent=compact()?70:0;
            text(dc,L"跳过图片重编码",rect(x+indent,top+(compact()?44:105),field-indent,24),Body,muted);
            if(fastCpu())text(dc,L"仅 CPU",rect(x+indent,top+(compact()?78:167),field-indent,24),Body,muted);
        }
        const int note=compact()?deviceTop()+59:top+235;
        const int room=bottom-(compact()?79:105)-note;
        if(room>24)text(dc,deviceHint(),rect(x,note,field,22),Small,muted);
        const auto hint=fast()?(loaded()?L"优化可能保留新版编码。":L"从原件快速打包可供旧版读取。"):
            selection(codec)!=0?L"手选像素编码优先。":
            maximum()?L"双路选优，预算限制额外试压。":L"抽样选择编解码合计最快的方案。";
        if(room>47)text(dc,hint,rect(x,note+23,field,22),Small,muted);
        if(room>70&&!fast())text(dc,scoreLegend,rect(x,note+46,field,22),Small,muted);
        if(room>93&&!fast())text(dc,L"新增编码需 Archive 1.6 解压。",rect(x,note+69,field,22),Small,muted);
    }

    void filter() {
        auto query=value(search);
        ListView_SetItemState(list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
        visible.clear();
        for(size_t i=0;i<contents.rows.size();i++)
            if(query.empty()||StrStrIW(contents.rows[i].path.c_str(),query.c_str()))visible.push_back(i);
        ListView_SetItemCountEx(list,int(visible.size()),0);
        InvalidateRect(list,nullptr,TRUE);
        enable(selectionBtn,false);
    }
    void display(Contents data) {
        ListView_SetItemCount(list,0);
        visible.clear();
        contents=std::move(data);
        SetWindowTextW(hwnd,loaded()?(contents.archive.filename().native()+L"  —  "+name).c_str():name);
        SetWindowTextW(search,L"");
        filter();layout();
    }
    bool message(UINT msg,WPARAM,LPARAM lp)override {
        if(msg!=WM_NOTIFY)return false;
        auto& hdr=*reinterpret_cast<NMHDR*>(lp);
        if(hdr.hwndFrom!=list)return false;
        if(hdr.code==LVN_GETDISPINFOW){
            auto& item=reinterpret_cast<NMLVDISPINFOW*>(lp)->item;
            if((item.mask&LVIF_TEXT)&&size_t(item.iItem)<visible.size()&&visible[item.iItem]<contents.rows.size()){
                const auto& row=contents.rows[visible[item.iItem]];
                Text s;
                switch(item.iSubItem){
                case 0:s=row.path;break;
                case 1:s=row.method;break;
                case 2:s=row.folder?L"—":bytes(row.size);break;
                case 3:s=row.folder||!loaded()?L"—":bytes(row.stored);break;
                }
                lstrcpynW(item.pszText,s.c_str(),item.cchTextMax);
            }
        }else if(hdr.code==LVN_ITEMCHANGED){
            enable(selectionBtn,!busy()&&selected()>=0);
            RECT heading=rect(0,top,split,55);
            InvalidateRect(hwnd,&heading,FALSE);
        }
        else if(hdr.code==NM_DBLCLK&&loaded()&&!busy()&&selected()>=0)extract(true);
        return true;
    }
    void append(Paths paths) {
        if(paths.empty())return;
        auto data=std::make_shared<Contents>();
        if(!loaded())data->rows=contents.rows;
        start(L"正在整理待打包文件…",[this,data,paths=std::move(paths)]{
            std::set<Text,PathLess> names;
            for(const auto& item:data->rows)names.insert(item.path);
            for(auto p:paths){
                p=normalizePath(std::move(p));
                if(!names.insert(p.native()).second)continue;
                WIN32_FILE_ATTRIBUTE_DATA file{};
                if(!GetFileAttributesExW(longPath(p).c_str(),GetFileExInfoStandard,&file))
                    throw std::runtime_error("无法读取 "+utf8(p.native()));
                Row row;
                row.path=p.native();
                row.size=(uint64_t(file.nFileSizeHigh)<<32)|file.nFileSizeLow;
                row.folder=file.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY;
                row.method=row.folder?L"文件夹":L"文件";
                data->rows.push_back(std::move(row));
            }
            return [this,data]{
                display(std::move(*data));
                report(L"可继续添加项目。单个文件夹会以其内容作为归档根目录。");
            };
        });
    }
    void inspect(Path path,Args args={},Text processor=L"cpu") {
        start(args.empty()?L"正在读取归档清单…":L"正在生成新归档…",[this,path,args,processor]{
            Text summary;
            if(!args.empty()){
                summary=command(L"shpack.exe",args,processor);
                progress(-1,L"正在读取新归档清单…");
            }
            auto data=std::make_shared<Contents>();
            data->archive=path;
            uint64_t expected=0;
            bool header=false;
            command(L"shpack.exe",{L"list",L"--tsv",path.native()},L"cpu",[&](std::string_view line){
                Fields fields{line};
                if(!header){
                    data->original=fields.number();
                    data->packed=fields.number();
                    expected=fields.number();
                    header=true;
                }else data->rows.push_back(fields.entry());
            });
            if(!header||data->rows.size()!=expected)throw std::runtime_error("未能读取完整的归档清单。");
            return [this,path,data,args,summary]{
                display(std::move(*data));
                if(args.empty())report(L"已读取清单。点击“校验归档”可验证全部文件。");
                else report(L"已保存   "+path.filename().native(),summary,path);
            };
        });
    }
    void create() {
        if(empty())return;
        const Path source=loaded()?contents.archive:Path(contents.rows.front().path);
        const Text base=loaded()?source.stem().native()+L"-优化":contents.rows.size()>1?
            L"新建归档":source.filename().native();
        Args args{loaded()?L"optimize":L"pack",L"--jobs",jobCount()};
        if(splitCPU())args.push_back(L"--independent");
        if(maximum()){
            auto seconds=value(budget);
            unsigned parsed=0;
            bool valid=!seconds.empty();
            for(wchar_t c:seconds){
                if(c<L'0'||c>L'9'||parsed>86400){valid=false;break;}
                parsed=parsed*10+unsigned(c-L'0');
            }
            if(!valid||parsed<1||parsed>86400){
                SetFocus(budget);
                throw std::runtime_error("额外试压时间须为 1 至 86400 之间的整数秒。");
            }
            args.insert(args.end(),{L"--max",L"--budget",seconds});
        }
        if(fast())args.push_back(L"--fast");
        else if(selectedMode().id!=shmode::Auto)args.insert(args.end(),{L"--codec",wide(selectedMode().command)});
        const Text engine=(fastCpu()||splitCPU())?L"cpu":device();
        if(engine==L"cpu")args.push_back(L"--cpu");
        else if(gpuBlocks())args.push_back(L"--gpu-zstd");
        Path dest=save(hwnd,loaded()?L"优化并另存归档":L"保存新归档",packs,L"shpack",
                       source.parent_path()/(base+L".shpack"));
        if(dest.empty())return;
        if(loaded())args.push_back(source.native());
        args.push_back(dest.native());
        if(!loaded())for(const auto& row:contents.rows)args.push_back(row.path);
        inspect(dest,std::move(args),engine);
    }
    void verifyAll() {
        if(!loaded())return;
        start(L"正在校验归档…",[this,src=contents.archive.native(),count=jobCount()]{
            auto summary=command(L"shpack.exe",{L"verify",L"--jobs",count,src},L"cpu");
            return [this,summary]{report(L"全部文件校验通过。",summary);};
        });
    }
    void extract(bool one) {
        if(!loaded())return;
        int item=selected();
        if(one&&item<0)return;
        auto parent=pick(hwnd,L"选择解压位置，将在此处新建子文件夹",allFiles,false,true);
        if(parent.empty())return;
        Path dest=destination(parent.front(),contents.archive);
        Args args{L"unpack",L"--jobs",jobCount(),contents.archive.native(),dest.native()};
        if(one)args.push_back(contents.rows[visible.at(item)].path);
        start(L"正在解压并校验…",[this,args,dest]{
            auto summary=command(L"shpack.exe",args,L"cpu");
            return [this,dest,summary]{report(L"已解压并通过校验   "+dest.native(),summary,dest);};
        });
    }
    void open()override {
        auto paths=pick(hwnd,L"打开 Mica 归档",packs);
        if(!paths.empty())inspect(paths.front());
    }
    void drop(Paths files)override {
        if(files.size()==1&&!_wcsicmp(files.front().extension().c_str(),L".shpack"))inspect(files.front());
        else append(std::move(files));
    }
    void action(int id,int event)override {
        if(id==Codec&&event==CBN_DROPDOWN&&selection(codec)<10){
            PostMessageW(codec,CB_SETTOPINDEX,0,0);
            return;
        }
        if(id==Independent&&event==BN_CLICKED){
            if(splitCPU()){
                select(devices,int(SendMessageW(devices,CB_GETCOUNT,0,0))-1);
                if(selectedMode().gpu())useCpuAlternative();
                SendMessageW(gpuZstd,BM_SETCHECK,BST_UNCHECKED,0);
            }
            refresh();return;
        }
        if(((id==Method||id==Device||id==Codec)&&event==CBN_SELCHANGE)||
           (id==GpuZstd&&event==BN_CLICKED)){
            if(id==GpuZstd&&gpuBlocks()&&device()==L"cpu")select(devices,0);
            if(!fast()&&selectedMode().gpu()&&device()==L"cpu"){
                if(id==Codec)select(devices,0);
                else useCpuAlternative();
            }
            if(id==Method||device()!=L"cpu")
                SendMessageW(independent,BM_SETCHECK,BST_UNCHECKED,0);
            if(device()==L"cpu")SendMessageW(gpuZstd,BM_SETCHECK,BST_UNCHECKED,0);
            layout();refresh();return;
        }
        switch(id){
        case Open:open();break;
        case Files:append(pick(hwnd,L"添加一个或多个文件",allFiles,true));break;
        case Folders:append(pick(hwnd,L"添加一个或多个文件夹",allFiles,true,true));break;
        case Search:if(event==EN_CHANGE)filter();break;
        case Verify:verifyAll();break;
        case Save:if(loaded())extract(false);else create();break;
        case Optimize:if(loaded())create();break;
        case Clear:if(!loaded()){display({});report(L"已清空待打包列表。");}break;
        case Selection:
            if(selected()<0)break;
            if(loaded())extract(true);
            else{
                const auto index=visible.at(selected());
                ListView_SetItemCount(list,0);
                contents.rows.erase(contents.rows.begin()+index);
                filter();
                report(L"已从列表移除，原文件保持不变。");
            }
            break;
        }
    }
    bool key(unsigned k,bool ctrl)override {
        if(ctrl&&k=='F'&&!empty()){
            SetFocus(search);SendMessageW(search,EM_SETSEL,0,-1);return true;
        }
        if(ctrl&&k=='S'&&!empty()){create();return true;}
        if(k==VK_DELETE&&GetFocus()==list&&!loaded()){action(Selection,0);return true;}
        return false;
    }
public:
    Archive():Window(L"Mica Archive",L"文件归档与逐字节还原"){}
};
}

int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int show) {
    return mica::Archive{}.run(show);
}
