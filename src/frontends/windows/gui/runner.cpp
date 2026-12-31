#include "ui.hpp"
#include "../../../engine/platform/windows/archive_io.hpp"
#include <wrl/client.h>
#include <charconv>
#include <type_traits>

namespace mica {
using Microsoft::WRL::ComPtr;

Text wide(std::string_view s) {
    const int size=MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),nullptr,0);
    Text result(size,0);
    if(size)MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),result.data(),size);
    return result;
}
std::string utf8(const Text& s) {
    const int size=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s.data(),int(s.size()),nullptr,0,nullptr,nullptr);
    if(!size && !s.empty())throw std::runtime_error("路径中含有无效的 Unicode 字符。");
    std::string result(size,0);
    if(size)WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s.data(),int(s.size()),result.data(),size,nullptr,nullptr);
    return result;
}
Text bytes(uint64_t n) {
    const wchar_t* units[]={L"B",L"KiB",L"MiB",L"GiB",L"TiB",L"PiB",L"EiB"};
    double size=double(n);
    unsigned i=0;
    while(size>=1024){size/=1024;++i;}
    wchar_t buf[48]{};
    std::swprintf(buf,std::size(buf),i?L"%.2f %ls":L"%.0f %ls",size,units[i]);
    return buf;
}
Path normalizePath(Path path) {
    return shfile::native::absolutePath(std::move(path));
}
Path longPath(const Path& path) {
    return shfile::native::extended(shfile::native::absolutePath(path));
}
bool pathMissing(const Path& path) {
    const auto ext=longPath(path);
    if(GetFileAttributesW(ext.c_str())!=INVALID_FILE_ATTRIBUTES)return false;
    const DWORD err=GetLastError();
    return err==ERROR_FILE_NOT_FOUND||err==ERROR_PATH_NOT_FOUND;
}

namespace {
void check(HRESULT status) {
    if(FAILED(status))throw std::runtime_error("Windows 未能打开文件选择器或读取所选路径。");
}
Path pathOf(IShellItem* item) {
    PWSTR raw=nullptr;
    check(item->GetDisplayName(SIGDN_FILESYSPATH,&raw));
    std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> name(raw,CoTaskMemFree);
    return Path(name.get());
}
void configure(IFileDialog* dialog,const wchar_t* title,FILEOPENDIALOGOPTIONS flags) {
    check(dialog->SetTitle(title));
    check(dialog->SetOptions(flags|FOS_PATHMUSTEXIST|FOS_FORCEFILESYSTEM|FOS_NOCHANGEDIR|FOS_DONTADDTORECENT));
}
}

Paths pick(HWND owner,const wchar_t* title,const COMDLG_FILTERSPEC& filter,bool multiple,bool folders) {
    ComPtr<IFileOpenDialog> dialog;
    check(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog)));
    configure(dialog.Get(),title,FOS_FILEMUSTEXIST|FOS_NODEREFERENCELINKS|
              (multiple?FOS_ALLOWMULTISELECT:0)|(folders?FOS_PICKFOLDERS:0));
    if(!folders)check(dialog->SetFileTypes(1,&filter));
    auto status=dialog->Show(owner);
    if(status==HRESULT_FROM_WIN32(ERROR_CANCELLED))return {};
    check(status);
    ComPtr<IShellItemArray> items;
    check(dialog->GetResults(&items));
    DWORD count=0;
    check(items->GetCount(&count));
    Paths paths;
    for(DWORD i=0;i<count;i++){
        ComPtr<IShellItem> item;
        check(items->GetItemAt(i,&item));
        paths.push_back(pathOf(item.Get()));
    }
    return paths;
}
Path save(HWND owner,const wchar_t* title,const COMDLG_FILTERSPEC& filter,
          const wchar_t* ext,const Path& suggestion) {
    ComPtr<IFileSaveDialog> dialog;
    check(CoCreateInstance(CLSID_FileSaveDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog)));
    // The CLI creates files exclusively. Do not present an overwrite prompt.
    configure(dialog.Get(),title,FOS_STRICTFILETYPES|FOS_NOREADONLYRETURN|FOS_NOTESTFILECREATE);
    check(dialog->SetFileTypes(1,&filter));
    check(dialog->SetDefaultExtension(ext));
    check(dialog->SetFileName(suggestion.filename().c_str()));
    ComPtr<IShellItem> folder;
    if(SUCCEEDED(SHCreateItemFromParsingName(suggestion.parent_path().c_str(),nullptr,IID_PPV_ARGS(&folder))))
        dialog->SetFolder(folder.Get());
    for(;;){
        auto status=dialog->Show(owner);
        if(status==HRESULT_FROM_WIN32(ERROR_CANCELLED))return {};
        check(status);
        ComPtr<IShellItem> item;
        check(dialog->GetResult(&item));
        auto path=pathOf(item.Get());
        if(pathMissing(path))return path;
        MessageBoxW(owner,L"已存在同名文件或文件夹，请另取名称。",title,MB_OK|MB_ICONINFORMATION);
    }
}
void revealFile(const Path& path) {
    PIDLIST_ABSOLUTE pidl=nullptr;
    if(FAILED(SHParseDisplayName(path.c_str(),nullptr,&pidl,0,nullptr)))
        throw std::runtime_error("找不到输出文件，可能已被移动。");
    const auto status=SHOpenFolderAndSelectItems(pidl,0,nullptr,0);
    CoTaskMemFree(pidl);
    if(FAILED(status))throw std::runtime_error("无法在资源管理器中定位输出。");
}

namespace {
Text quote(const Text& arg) {
    // CommandLineToArgvW doubles backslashes only at a quote or the end.
    Text s=L"\"";
    size_t slash=0;
    for(wchar_t c:arg){
        if(c==L'\\'){++slash;continue;}
        s.append(c==L'"'?slash*2+1:slash,L'\\');
        slash=0;
        s+=c;
    }
    return s.append(2*slash,L'\\')+L"\"";
}
Text environment(const Text& gpu) {
    std::unique_ptr<wchar_t,decltype(&FreeEnvironmentStringsW)>
        env(GetEnvironmentStringsW(),FreeEnvironmentStringsW);
    if(!env)throw std::runtime_error("无法读取本进程的环境。");
    Args vars={L"MICA_GPU="+gpu,L"SHPACK_PROGRESS=1"};
    for(auto p=env.get();*p;p+=wcslen(p)+1){
        if(_wcsnicmp(p,L"MICA_GPU=",9)&&_wcsnicmp(p,L"SHPACK_PROGRESS=",16))vars.emplace_back(p);
    }
    std::sort(vars.begin(),vars.end(),[](const Text& a,const Text& b){
        return CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_LESS_THAN;
    });
    Text block;
    for(const auto& var:vars){block+=var;block+=L'\0';}
    return block; // c_str adds the second terminator.
}

struct Handle {
    HANDLE h=nullptr;
    Handle()=default;
    Handle(const Handle&)=delete;
    void close(){if(h && h!=INVALID_HANDLE_VALUE)CloseHandle(h);h=nullptr;}
    ~Handle(){close();}
};
}

Text Window::command(const wchar_t* exe,const Args& args,const Text& gpu,
                     const std::function<void(std::string_view)>& row) {
    Text module(32768,0);
    const auto size=GetModuleFileNameW(nullptr,module.data(),DWORD(module.size()));
    if(!size || size>=module.size())throw std::runtime_error("无法定位应用程序目录。");
    module.resize(size);
    const Path binary=Path(module).parent_path()/exe;
    Text cmd=quote(binary.native());
    for(const auto& value:args){
        cmd+=L" "+quote(value);
        if(cmd.size()>=32767)throw std::runtime_error("所选路径总长度超过 Windows 命令行限制，请改选上级文件夹。");
    }
    auto env=environment(gpu);
    Handle input,reader,writer,process;
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES),nullptr,TRUE};
    input.h=CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&security,
                        OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(input.h==INVALID_HANDLE_VALUE || !CreatePipe(&reader.h,&writer.h,&security,0) ||
       !SetHandleInformation(reader.h,HANDLE_FLAG_INHERIT,0))
        throw std::runtime_error("无法创建命令行通信管道。");
    // File pickers and graphics drivers can own other inheritable handles.
    // Only the null input and this job's output pipe belong in the CLI.
    SIZE_T needed=0;
    InitializeProcThreadAttributeList(nullptr,1,0,&needed);
    std::vector<uint8_t> storage(needed);
    auto attributes=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if(!needed||!InitializeProcThreadAttributeList(attributes,1,0,&needed))
        throw std::runtime_error("无法设置子进程属性。");
    std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>,decltype(&DeleteProcThreadAttributeList)>
        owner(attributes,DeleteProcThreadAttributeList);
    HANDLE handles[]={input.h,writer.h};
    if(!UpdateProcThreadAttribute(attributes,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                  handles,sizeof(handles),nullptr,nullptr))
        throw std::runtime_error("无法设置子进程管道。");
    STARTUPINFOEXW si{};
    si.lpAttributeList=attributes;
    si.StartupInfo.cb=sizeof(si);
    si.StartupInfo.dwFlags=STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput=input.h;
    si.StartupInfo.hStdOutput=si.StartupInfo.hStdError=writer.h;
    PROCESS_INFORMATION pi{};
    if(!CreateProcessW(binary.c_str(),cmd.data(),nullptr,nullptr,TRUE,
                       CREATE_NO_WINDOW|CREATE_UNICODE_ENVIRONMENT|EXTENDED_STARTUPINFO_PRESENT,
                       env.data(),binary.parent_path().c_str(),&si.StartupInfo,&pi))
        throw std::runtime_error(utf8(Text(L"无法启动 ")+exe+L"，请将它和本应用放在同一目录。"));
    process.h=pi.hProcess;
    CloseHandle(pi.hThread);
    writer.close();

    std::string output,line;
    auto parse=[&](std::string_view s){
        if(!s.empty()&&s.back()=='\r')s.remove_suffix(1);
        if(s.empty())return;
        if(s.substr(0,13)=="SHP_PROGRESS\t"){
            std::string_view fields[5];
            for(auto& f:fields){
                auto i=s.find('\t');
                if(i==s.npos)return;
                f=s.substr(0,i);s.remove_prefix(i+1);
            }
            int pct=0;
            std::from_chars(fields[1].data(),fields[1].data()+fields[1].size(),pct);
            Text task=wide(fields[4]);
            if(fields[3]!="0")task+=L"   "+wide(fields[2])+L" / "+wide(fields[3]);
            if(!s.empty())task+=L"   "+wide(s);
            progress(std::clamp(pct,0,100),std::move(task));
        }else if(row && s[0]>='0' && s[0]<='9')row(s);
        else if(output.size()<65536){output.append(s);output+="\r\n";}
    };
    // Drain the pipe even if a malformed list row fails parsing. The child
    // must be able to close stdout before we wait for its exit status.
    std::exception_ptr failure;
    char data[16384];
    DWORD read=0;
    while(ReadFile(reader.h,data,sizeof(data),&read,nullptr)&&read){
        if(failure)continue;
        try{
            for(size_t i=0;i<read;i++){
                if(data[i]=='\n'){parse(line);line.clear();}
                else if(line.size()<65536)line+=data[i];
            }
        }catch(...){failure=std::current_exception();}
    }
    WaitForSingleObject(process.h,INFINITE);
    if(!failure&&!line.empty()){
        try{parse(line);}
        catch(...){failure=std::current_exception();}
    }
    DWORD code=0;
    if(!GetExitCodeProcess(process.h,&code)||code)
        throw std::runtime_error(output.empty()?"命令行未能完成操作，退出码 "+std::to_string(code):output);
    if(failure)std::rethrow_exception(failure);
    if(output.size()>=2)output.resize(output.size()-2);
    return wide(output);
}
}
