#include "app.hpp"
#include "dialogs.hpp"
#include "image_source_types.hpp"
#include <shellapi.h>
#include <cmath>

namespace mica::win2 {
namespace {
std::string extension(const Path& p){
    auto e=p.extension().u8string();
    for (auto& c:e) if(c>='A'&&c<='Z') c+=32;
    return e;
}
uint64_t sum(const std::vector<Source>& items) {
    uint64_t n=0;
    for(const auto& item:items) n+=item.bytes;
    return n;
}
}

Text wide(const std::string& s){
    if(s.empty()) return {};
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),nullptr,0);
    if(!n) return L"无法读取名称";
    Text t(n,0);
    MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),t.data(),n);
    return t;
}
Text bytes(uint64_t size){
    constexpr const wchar_t* units[]={L"B",L"KB",L"MB",L"GB",L"TB",L"PB"};
    double value=double(size);
    unsigned i=0;
    while (value>=1024 && i<5){++i;value/=1024;}
    wchar_t buf[64];
    std::swprintf(buf,64,value<10 && std::floor(value)!=value?L"%.1f %ls":L"%.0f %ls",value,units[i]);
    return buf;
}
Text shortName(const Text& name,float space,float font){
    float n=0;
    for(auto ch:name) n+=(ch<128?.56f:1.f)*font;
    if(n<=space || name.size()<6) return name;
    const auto count=std::max<size_t>(2,size_t(std::max(0.f,space-font*2)*name.size()/n));
    size_t a=(count+1)/2,b=name.size()-count/2;
    if(a && IS_HIGH_SURROGATE(name[a-1])) --a;
    if(b<name.size() && IS_LOW_SURROGATE(name[b])) ++b;
    return name.substr(0,a)+L"…"+name.substr(b);
}
Text folderName(const Path& p){return p.filename().empty()?p.parent_path().filename().wstring():p.filename().wstring();}
bool imageFile(const Path& path){
    const auto e=extension(path);
    return e==".png" || e==".bmp" || gsc::image_source::supportedExtension(e);
}
size_t App::current() const{
    if (archive() && previewing && pictureId<index.rows.size()) return pictureId;
    if (archive()) return focus<visible().size()?visible()[focus]:Catalog::root;
    return focus<sources.size()?focus:Catalog::root;
}
Text App::currentName() const{
    const auto id=current();
    if (archive() && id!=Catalog::root) return index.rows[id].name;
    if (encode() && id!=Catalog::root) return folderName(sources[id].path);
    return folderName(doc);
}
Text App::title() const{
    if (review) return L"已选项目";
    if (archive()) return index.folder==Catalog::root?folderName(doc):index.rows[index.folder].name;
    if (page==Page::create) return L"新建归档";
    if (encode() && sources.empty()) return L"编码图片";
    if (page==Page::home) return L"Mica";
    return currentName();
}
Text App::summary() const{
    if(archive()){
        if(index.selectedCount()) return L"已选 "+std::to_wstring(index.selectedCount())+L" 项  ·  "+bytes(index.selectedBytes());
        return std::to_wstring(visible().size())+L" 项  ·  "+bytes(index.folder==Catalog::root?index.info.original:index.rows[index.folder].size);
    }
    if (encode() || page==Page::create)
        return std::to_wstring(sources.size())+(encode()?L" 张图片  ·  ":L" 项  ·  ")+bytes(sum(sources));
    if (page==Page::image) return verified?L"校验通过":L"内容未校验";
    return L"就绪";
}
bool App::canPixelPack() const{
    return !sources.empty() && std::all_of(sources.begin(),sources.end(),[](const Source& s){return extension(s.path)==".png";});
}
void App::updateTitle(){
    auto t=doc.empty()?L"Mica":folderName(doc)+L"  —  Mica";
    SetWindowTextW(window,t.c_str());
}
void App::setMessage(Text value,bool error){
    failed=error;
    message=value.empty()?summary():std::move(value);
    SetWindowTextW(status,message.c_str());
    redraw();
}
void App::error(std::exception_ptr ex){
    try {std::rethrow_exception(ex);}
    catch(const gsc::Cancelled&) {setMessage(L"已取消");}
    catch(const gsc::BudgetError&) {setMessage(L"失败 · 超出内存预算，可在设置中调整",true);}
    catch(const std::exception& e) {setMessage(L"失败 · "+wide(e.what()),true);}
    catch(...) {setMessage(L"失败 · 无法完成任务",true);}
}
void App::queue(Work type,Text label,Worker::Work fn){
    gsc::ReadOptions options;
    options.jobs=std::clamp(std::thread::hardware_concurrency()/2,1u,6u);
    options.backend=backend;
    options.maxBytes=limit;
    if (archive()) options.expectedIndex=index.info.indexSha256;
    job=type;
    stopping=false;
    event.reset();
    setMessage(std::move(label));
    ticket=worker.submit(options,std::move(fn));
    syncProgress();
}
void App::poll(){
    if(closing && worker.idle()){DestroyWindow(window);return;}
    if (busy()){
        auto update=worker.poll();
        if(update.ticket!=ticket) return;
        bool changed=bool(update.progress);
        if(changed) event=std::move(update.progress);
        if(update.finished) {
            auto previous=job;
            const bool abandoned=stopping && previous==Work::image;
            job=Work::idle;
            lastUsage=update.usage;
            SetPropW(window,L"Mica.PeakDeviceBytes",HANDLE(UINT_PTR(lastUsage.peakDeviceBytes)));
            stopping=false;
            if(abandoned){
                event.reset();
                setMessage(L"已取消");
            } else if(update.error){
                if(page==Page::image) verified=false;
                if(previous==Work::image || active.width) {
                    if(event && event->state==gsc::TaskState::succeeded) event.reset();
                    const auto id=pictureId;
                    resetImage();
                    pictureId=id;
                }
                error(update.error);
            } else if(update.apply) update.apply();
            SetPropW(window,L"Mica.PreviewBytes",HANDLE(UINT_PTR(active.bgra.size())));
            syncProgress();
            redraw();
        } else if (event && changed && !stopping) {
            Text label=wide(event->label);
            if(event->determinate) label+=L"  "+std::to_wstring(event->percent)+L"%";
            if(event->unit==gsc::Unit::items && event->total)
                label+=L"  ·  "+std::to_wstring(event->completed)+L"/"+std::to_wstring(event->total);
            if(!event->name.empty()) label+=L"  "+wide(event->name);
            if(label!=message) setMessage(label);
            syncProgress();
        }
    }
    if (active.width && !busy()) {
        BOOL low=FALSE;
        if(pressure) QueryMemoryResourceNotification(pressure,&low);
        if(low || Clock::now()-touched>120s){
            resetImage();
            previewing=false;
            setMessage(L"预览已释放  ·  按空格重新打开");
            adjustControls();
        }
    }
}
void App::stopWork(){
    if (!busy() || stopping) return;
    if (job==Work::image){
        const auto id=pictureId;
        resetImage();
        pictureId=id;
    }
    stopping=true;
    worker.cancel();
    setMessage(L"正在取消…");
    syncProgress();
}
void App::resetImage(){
    canvas.releaseImage();
    active={};
    RemovePropW(window,L"Mica.PreviewBytes");
    pictureId=Catalog::root;
    zoom=panX=panY=0;
    originalVerified=false;
    panning=false;
}
void App::reset(Page next){
    worker.discard();
    job=Work::idle;
    stopping=false;
    resetImage();
    event.reset();
    index={};header={};imageFileInfo={};doc.clear();lastSaved.clear();
    sources.clear();marked.clear();
    page=next; focus=0;
    verified=review=previewing=filtering=pixels=false;
    scroll=navScroll=0;
    keyboard=hover=down=-1;
    SetWindowTextW(search,L"");
    updateTitle();setMessage();
    syncProgress();adjustControls();
}
void App::refresh(bool resetScroll){
    if(resetScroll){focus=0;scroll=0;}
    hover=keyboard=-1;
    showFocus=false;
    updateTitle();
    setMessage();
    adjustControls();
}
void App::navigate(size_t id){
    if(!archive()) return;
    review=false;
    index.navigate(id);
    refresh();
    setMessage(title()+L"  ·  "+summary());
}
void App::ensureVisible(){
    if(encode()){
        const float y=32.f*focus;
        navScroll=std::max(0.f,std::min(y,std::max(navScroll,y+90-h)));
        return;
    }
    float y=cellHeight*(focus/std::max(1,columns));
    scroll=std::max(0.f,std::min(y,std::max(scroll,y+cellHeight-(h-116))));
}
void App::focusAt(size_t pos){
    size_t n=archive()?visible().size():sources.size();
    if(!n)return;
    focus=std::min(pos,n-1);
    showFocus=true;
    ensureVisible();
    if(encode()) openPreview();
    else redraw();
}
void App::toggle(size_t id){
    if(!archive() || id>=index.rows.size()) return;
    index.toggle(id);
    if(review){
        marked=index.selectedIds();
        if(marked.empty()) {review=false;refresh();return;}
        focus=std::min(focus,marked.size()-1);
    }
    setMessage();
}

void App::menu(Popup type,float x,float y){
    HMENU popup=CreatePopupMenu();
    auto add=[&](int id,const wchar_t* label,bool enabled=true,bool checked=false){
        AppendMenuW(popup,MF_STRING|(enabled?0:MF_GRAYED)|(checked?MF_CHECKED:0),id,label);
    };
    auto sep=[&]{AppendMenuW(popup,MF_SEPARATOR,0,nullptr);};
    if(type==Popup::add){
        add(AddFiles,encode()?L"添加图片…":L"添加文件…");
        add(AddFolder,L"添加文件夹…");
    } else if(type==Popup::mode){
        add(Preserve,L"保留原件",true,!pixels);
        add(Pixels,L"仅保留像素 (PNG)",canPixelPack(),pixels);
    } else if(type==Popup::speed){
        add(Standard,L"标准",true,!fast);add(Fast,L"快速",true,fast);
    } else if(type==Popup::options){
        if(page==Page::create || encode()){
            add(Standard,L"标准",true,!fast);add(Fast,L"快速",true,fast);sep();
        }
        add(Auto,L"自动选择设备",true,backend==gsc::Backend::automatic);
        add(CPU,L"CPU",true,backend==gsc::Backend::cpu);
#ifdef MICA_CUDA
        add(CUDA,L"CUDA",true,backend==gsc::Backend::cuda);
#endif
        sep();
        add(BudgetSmall,L"预览上限  64 MiB",true,limit==(64u<<20));
        add(BudgetNormal,L"预览上限  256 MiB",true,limit==(256u<<20));
        add(BudgetLarge,L"预览上限  512 MiB",true,limit==(512u<<20));
    } else {
        if (previewing || page==Page::image || archive()) {
            if(!previewing) add(Preview,L"预览\t空格",!archive()||(current()!=Catalog::root&&index.rows[current()].image));
            add(Information,L"信息\tCtrl+I");
            add(Verify,archive()&&index.selectedCount()?L"校验所选\tCtrl+V":L"完整校验\tCtrl+V");
            if(page==Page::image || previewing)
                add(Export,page==Page::image&&!header.hasOriginal()?L"导出 PNG…":L"导出原件…");
            if(previewing) {
                add(Fit,L"适应窗口\t0");
                add(OneToOne,L"实际尺寸\t1");
                add(LeavePreview,L"返回\tEsc");
            }
            sep();
        }
        if(archive() && !previewing){
            add(List,L"列表",true,layout==Layout::list);
            add(Gallery,L"画廊",true,layout==Layout::gallery);
            add(Compact,L"紧凑",true,layout==Layout::compact);
            add(Search,L"查找\tCtrl+F");
            add(SelectAll,L"全选本目录可见项\tCtrl+A",!review && !visible().empty());
            add(Review,L"查看已选",index.selectedCount()>0);
            add(Clear,L"清空勾选",index.selectedCount()>0);
            sep();
        }
        if (page==Page::create || encode()) {
            add(AddFiles,L"添加文件…");
            add(AddFolder,L"添加文件夹…");
            add(Remove,L"移出清单\tDel",!sources.empty());
            sep();
        }
        if(!lastSaved.empty()) add(Reveal,L"在资源管理器中显示");
        add(Open,L"打开…\tCtrl+O");
        add(NewArchive,L"新建归档\tCtrl+N");
        add(NewImages,L"编码图片\tCtrl+E");
        add(Settings,L"资源设置…");
        if(page!=Page::home) add(CloseDoc,L"关闭文档\tCtrl+W");
    }
    POINT pt{};
    if(x>=0&&y>=0){
        pt={LONG(x*scale),LONG(y*scale)};ClientToScreen(window,&pt);
    } else GetCursorPos(&pt);
    auto chosen=TrackPopupMenuEx(popup,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,window,nullptr);
    DestroyMenu(popup);
    if(chosen)command(chosen);
}
void App::info(){
    Text text=doc.wstring();
    if(archive()){
        text+=L"\n\nGSA1   ·   "+std::to_wstring(index.info.entries)+L" 项   ·   "+
                std::to_wstring(index.info.blocks)+L" 个批次\n"+bytes(index.info.original)+L"   →   "+bytes(index.info.packed);
        const auto id=current();
        if(id!=Catalog::root) {
            const auto& e=index.rows[id];
            text+=L"\n\n"+wide(e.path)+L"\n"+e.kind+L"   ·   "+bytes(e.size)+L"   →   "+bytes(e.stored);
        }
        text+=L"\n共享批次的存储大小按比例分摊。";
    } else if(page==Page::image){
        text+=L"\n\nGSC1  ·  "+wide(header.record)+L"  ·  "+bytes(header.packed);
        if(header.width) text+=L"\n"+std::to_wstring(header.width)+L" × "+std::to_wstring(header.height);
        if(header.hasOriginal()) text+=L"\n原件  "+wide(header.extension)+L"  ·  "+bytes(header.original)+
               L"\n\n声明的 SHA-256\n"+wide(header.sha256);
    }
    if(active.width)text+=L"\n\n显示尺寸  "+std::to_wstring(active.width)+L" × "+std::to_wstring(active.height);
    if(lastUsage.peakDeviceBytes) text+=L"\n设备缓冲峰值  "+bytes(lastUsage.peakDeviceBytes);
    text+=verified?L"\n内容校验通过":originalVerified?L"\n当前原件 SHA-256 校验通过":
        active.width?L"\n像素预览，未进行完整原件校验":L"\n内容未校验";
    MessageBoxW(window,text.c_str(),L"Mica  ·  信息",MB_OK|MB_ICONINFORMATION);
}
void App::command(int cmd,size_t id){
    touched=Clock::now();
    if(blocking() && cmd!=Cancel && cmd!=CloseDoc)return;
    switch(cmd){
        case Cancel: stopWork();break;
        case Open: choose(false,false);break;
        case CloseDoc: if(blocking()){stopWork();break;} reset();output.clear();break;
        case NewArchive: output.clear();reset(Page::create);break;
        case NewImages: output.clear();reset(Page::encode);break;
        case AddMenu: menu(Popup::add);break;
        case AddFolder: choose(true,true);break;
        case AddFiles: choose(false,true);break;
        case Settings: menu(Popup::options);break;
        case More: menu(Popup::main);break;
        case Information: info();break;
        case Speed: menu(encode()?Popup::mode:Popup::speed);break;
        case ChooseSpeed: menu(Popup::speed);break;
        case ChooseDestination:
            if(single()){
                auto suggestion=output.empty()?sources.front().path:output;
                suggestion.replace_extension(L".gsc");
                auto dest=chooseOutput(window,suggestion,false);
                if(!dest.empty()){output=dest;redraw();}
            }
            break;
        case Preserve: pixels=false;redraw();break;
        case Pixels: pixels=canPixelPack();redraw();break;
        case Standard: case Fast: fast=cmd==Fast;redraw();break;
        case Auto: case CPU: case CUDA:
            backend=cmd==CPU?gsc::Backend::cpu:cmd==CUDA?gsc::Backend::cuda:gsc::Backend::automatic;
            setMessage(L"设备  ·  "+wide(gsc::backendName(backend)));break;
        case BudgetSmall: case BudgetNormal: case BudgetLarge:
            limit=size_t(cmd==BudgetSmall?64:cmd==BudgetNormal?256:512)<<20;
            if (job==Work::image || previewing || active.width) openPreview();
            break;
        case Primary:
            if(page==Page::image&&!previewing)openPreview();
            else if(page==Page::home) choose(false,false);
            else createOutput(previewing);
            break;
        case Export: createOutput(true);break;
        case Verify: verify();break;
        case Preview: case Retry: openPreview();break;
        case LeavePreview: if(previewing)leavePreview();break;
        case Previous: case Next: nextImage(cmd==Next?1:-1);break;
        case Fit: zoomTo(0);break;
        case OneToOne: zoomTo(1);break;
        case ZoomIn: case ZoomOut: zoomTo(actualScale*(cmd==ZoomIn?1.25f:.8f));break;
        case Sidebar: showSide=!showSide;resize();break;
        case Search:
            if (!archive() || previewing) break;
            if (review) {review=false;refresh();}
            filtering=!filtering;
            if (!filtering){SetWindowTextW(search,L"");index.filter({});refresh();}
            adjustControls();
            SetFocus(filtering?search:window);redraw();break;
        case Back: case Forward:
            if(encode() || previewing){nextImage(cmd==Back?-1:1);break;}
            if(review){review=false;refresh();}
            else if(archive() && (cmd==Back?index.back():index.forward())) {refresh();setMessage(title()+L"  ·  "+summary());}
            break;
        case ToParent: if(archive()&&index.folder!=Catalog::root)navigate(index.parent(index.folder));break;
        case Gallery: case List: case Compact:
            layout=cmd==Gallery?Layout::gallery:cmd==Compact?Layout::compact:Layout::list;
            scroll=0;refresh(false);break;
        case NavFolder: navigate(id);break;
        case SelectAll: case SelectNone:
            if(archive()&&!review){index.selectVisible(cmd==SelectAll);setMessage();}break;
        case Toggle: toggle(current());break;
        case MarkRow: toggle(id);break;
        case Clear: index.clear();marked.clear();review=false;refresh();break;
        case Review: case EndReview:
            review=cmd==Review && index.selectedCount();
            marked=index.selectedIds();refresh();break;
        case Enter:
            if(archive() && current()!=Catalog::root && index.rows[current()].directory)navigate(current());
            else openPreview();
            break;
        case FileRow:
            if(archive()){
                auto i=std::find(visible().begin(),visible().end(),id);
                if(i!=visible().end()) focusAt(size_t(i-visible().begin()));
            } else focusAt(id);
            break;
        case QueueRow:focusAt(id);break;
        case Remove: case RemoveSource:
            if(cmd==Remove)id=current();
            if ((page==Page::create || encode()) && id<sources.size()) {
                output.clear();
                if (job==Work::image) stopWork();
                sources.erase(sources.begin()+id);resetImage();
                if(!canPixelPack())pixels=false;
                focus=sources.empty()?0:std::min(focus,sources.size()-1);
                refresh(false);
                if (encode()&&!sources.empty())openPreview();
            }
            break;
        case Reveal:
            if(!lastSaved.empty()){
                const auto args=L"/select,\""+lastSaved.wstring()+L"\"";
                ShellExecuteW(window,L"open",L"explorer.exe",args.c_str(),nullptr,SW_SHOW);
            }
            break;
    }
}
} // namespace mica::win2
