#pragma once
// The on-disk archive uses UTF-8 and '/'. Only this boundary needs Win32
// device-name rules, extended-length paths, attributes and file handles.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>

namespace shfile::native {
namespace fs=std::filesystem;
using Error=std::runtime_error;

// Reject device names even with extensions, spaces before the extension or
// superscript digits. The caller must never silently rename an archive item.
inline void checkComponent(const fs::path& part){
    const auto& name=part.native();
    if(name.empty()||name.back()==L'.'||name.back()==L' '||
       name.find_first_of(L"<>:\"/\\|?*")!=std::wstring::npos||
       std::any_of(name.begin(),name.end(),[](wchar_t c){return c<32;}))
        throw Error("Windows 不支持此名称："+part.u8string());
    auto stem=name.substr(0,name.find(L'.'));
    while(!stem.empty()&&stem.back()==L' ')stem.pop_back();
    for(auto& c:stem)if(c>=L'a'&&c<=L'z')c-=L'a'-L'A';
    if(stem==L"CON"||stem==L"PRN"||stem==L"AUX"||stem==L"NUL"||
       stem==L"CONIN$"||stem==L"CONOUT$"||
       (stem.size()==4&&(stem.compare(0,3,L"COM")==0||stem.compare(0,3,L"LPT")==0)&&
        std::wstring_view(L"0123456789¹²³").find(stem[3])!=std::wstring_view::npos))
        throw Error("Windows 保留设备名："+part.u8string());
}

// Prefix only absolute, normalized paths. This also works when the machine
// has LongPathsEnabled turned off. Accept long names supplied by the shell.
inline fs::path absolutePath(fs::path path){
    if(path.empty())throw Error("路径不能为空");
    path.make_preferred();
    const auto& s=path.native();
    if(s.compare(0,8,LR"(\\?\UNC\)")==0)path=LR"(\\)"+s.substr(8);
    else if(s.compare(0,4,LR"(\\?\)")==0){
        if(s.size()<7||s[5]!=L':'||s[6]!=L'\\')throw Error("不支持设备路径");
        path=s.substr(4);
    }else if(s.compare(0,4,LR"(\\.\)")==0)throw Error("不支持设备路径");
    if(!path.is_absolute())path=fs::absolute(path);
    path=path.lexically_normal();
    if(path.filename().empty()&&path!=path.root_path())path=path.parent_path();
    return path;
}
inline fs::path extended(const fs::path& absolute){
    auto& name=absolute.native();
    if(name.compare(0,2,LR"(\\)")==0)return LR"(\\?\UNC\)"+name.substr(2);
    return LR"(\\?\)"+name;
}
inline DWORD attributes(const fs::path& path){
    auto a=GetFileAttributesW(path.c_str());
    if(a==INVALID_FILE_ATTRIBUTES)throw Error("无法访问路径："+path.u8string());
    if(a&FILE_ATTRIBUTE_REPARSE_POINT)throw Error("不跟随符号链接或重解析点："+path.u8string());
    return a;
}
inline void checkParents(const fs::path& absolute){
    auto root=absolute.root_path();
    auto path=root;
    // A bare UNC share is not a directory queryable by GetFileAttributesW.
    bool share=root.native().compare(0,2,LR"(\\)")==0;
    for(const auto& part:absolute.relative_path()){
        checkComponent(part);
        path/=part;
        if(share){share=false;continue;}
        if(path!=absolute)attributes(extended(path));
    }
}
inline fs::path inputPath(const fs::path& path){
    const auto absolute=absolutePath(path);
    checkParents(absolute);
    auto real=extended(absolute);
    attributes(real);
    return real;
}
inline fs::path outputPath(const fs::path& path){
    const auto absolute=absolutePath(path);
    checkParents(absolute);
    return extended(absolute);
}
inline uint32_t sourceMode(const fs::path& path,fs::file_status status){
    checkComponent(path.filename());
    const auto a=attributes(path);
    return (fs::is_directory(status)?0755u:0644u)&(a&FILE_ATTRIBUTE_READONLY?0555u:0777u);
}
inline fs::path child(const fs::path& root,const std::string& name){
    attributes(root);
    fs::path result=root;
    for(const auto& part:fs::u8path(name)){
        checkComponent(part);
        if(result!=root)attributes(result);
        result/=part;
    }
    return result;
}

using Handle=HANDLE;
inline Handle create(const fs::path& path,uint32_t){
    auto h=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,
                       FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(h==INVALID_HANDLE_VALUE)throw Error("无法创建文件或目标已存在："+path.u8string());
    return h;
}
inline bool close(Handle h){return CloseHandle(h)!=0;}
inline size_t write(Handle h,const uint8_t* data,size_t size){
    DWORD done=0;
    if(!WriteFile(h,data,DWORD(std::min<size_t>(size,1u<<30)),&done,nullptr))return 0;
    return done;
}
inline bool truncate(Handle h,uint64_t offset){
    LARGE_INTEGER pos{};
    pos.QuadPart=LONGLONG(offset);
    return SetFilePointerEx(h,pos,nullptr,FILE_BEGIN)&&SetEndOfFile(h);
}
inline bool makeDirectory(const fs::path& path){return CreateDirectoryW(path.c_str(),nullptr)!=0;}
inline fs::path temporary(const fs::path& parent){
    for(int tries=0;tries<8;tries++){
        uint8_t random[16];
        if(BCryptGenRandom(nullptr,random,sizeof(random),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)break;
        std::wstring name=L".shpack.";
        for(auto b:random){
            constexpr wchar_t hex[]=L"0123456789abcdef";
            name+=hex[b>>4];name+=hex[b&15];
        }
        auto path=parent/name;
        if(makeDirectory(path))return path;
        if(GetLastError()!=ERROR_ALREADY_EXISTS)break;
    }
    throw Error("无法创建暂存目录，检查上级目录");
}
inline bool publish(const fs::path& from,const fs::path& to){
    // No REPLACE_EXISTING or COPY_ALLOWED. A race for the name fails closed.
    // An indexer can briefly hold a freshly closed child without delete
    // sharing. Even renaming the enclosing directory then fails. Limit
    // retries for these lock errors to 635 ms in total.
    for(DWORD delay=5;;delay*=2){
        if(MoveFileExW(from.c_str(),to.c_str(),0))return true;
        const DWORD code=GetLastError();
        if(delay>320||(code!=ERROR_SHARING_VIOLATION&&code!=ERROR_LOCK_VIOLATION&&
                       code!=ERROR_ACCESS_DENIED))return false;
        Sleep(delay);
    }
}
inline void removeStage(const fs::path& path){
    // A failed operation can have the same transient locks on its partial
    // files. remove_all is idempotent when a previous pass removed some.
    std::error_code ec;
    for(DWORD delay=5;;delay*=2){
        fs::remove_all(path,ec);
        if(!ec||delay>320)return;
        Sleep(delay);
    }
}
}
