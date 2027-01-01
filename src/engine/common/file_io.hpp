#pragma once
// Studio and Archive both write complete, verified outputs to an exclusive
// staging directory on the target volume. Publication must never replace
// an existing file or directory, even if another writer wins the race.
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>
#if defined(_WIN32)
#include "../platform/windows/archive_io.hpp"
#else
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace shfile::native {
namespace fs=std::filesystem;
using Handle=int;
inline fs::path absolutePath(const fs::path& path){return fs::absolute(path).lexically_normal();}
inline fs::path inputPath(const fs::path& path){return path;}
inline fs::path outputPath(const fs::path& path){return path;}
inline uint32_t sourceMode(const fs::path&,fs::file_status status){
    return uint32_t(status.permissions())&0777;
}
inline fs::path child(const fs::path& root,const std::string& name){return root/name;}
inline Handle create(const fs::path& path,uint32_t mode){
    int fd=::open(path.c_str(),O_CREAT|O_EXCL|O_NOFOLLOW|O_WRONLY,mode_t(mode));
    if(fd<0)throw std::runtime_error("无法打开文件或目标已存在");
    return fd;
}
inline bool close(Handle h){return ::close(h)==0;}
inline size_t write(Handle h,const uint8_t* data,size_t size){
    ssize_t n;
    do{n=::write(h,data,size);}while(n<0&&errno==EINTR);
    return n>0?size_t(n):0;
}
inline bool truncate(Handle h,uint64_t offset){
    return ::ftruncate(h,off_t(offset))==0&&::lseek(h,off_t(offset),SEEK_SET)==off_t(offset);
}
inline bool makeDirectory(const fs::path& path){return ::mkdir(path.c_str(),0700)==0;}
inline fs::path temporary(const fs::path& parent){
    auto name=(parent/".shpack.XXXXXXXX").string();
    if(!::mkdtemp(name.data()))throw std::runtime_error("无法创建暂存目录，检查上级目录");
    return name;
}
inline bool publish(const fs::path& from,const fs::path& to){
#if defined(__linux__)
    // Keep publication atomic even if the destination appears after staging.
    return ::renameat2(AT_FDCWD,from.c_str(),AT_FDCWD,to.c_str(),RENAME_NOREPLACE)==0;
#else
    return ::renamex_np(from.c_str(),to.c_str(),RENAME_EXCL)==0;
#endif
}
inline void removeStage(const fs::path& path){
    std::error_code ec;
    fs::remove_all(path,ec);
}
}
#endif

namespace shfile {
namespace fs=std::filesystem;
using native::absolutePath;
using native::inputPath;
using native::sourceMode;
using Error=std::runtime_error;

class Output {
    native::Handle value;
    bool open=true;
public:
    explicit Output(const fs::path& path,uint32_t mode=0600):value(native::create(path,mode)){}
    Output(const Output&)=delete;
    Output& operator=(const Output&)=delete;
    ~Output(){if(open)native::close(value);}
    void write(const uint8_t* p,size_t n){
        while(n){
            size_t done=native::write(value,p,n);
            if(!done)throw Error("写入失败，检查磁盘可用空间和权限");
            p+=done;n-=done;
        }
    }
    void write(const std::vector<uint8_t>& b){write(b.data(),b.size());}
    void truncate(uint64_t offset){
        if(!native::truncate(value,offset))throw Error("无法回收试压数据");
    }
    void finish(){
        open=false;
        if(!native::close(value))throw Error("保存失败");
    }
    friend class Stage;
};

class Stage {
    fs::path dest;
#ifdef _WIN32
    // Apply read-only attributes only after every file has been restored.
    // Reset them if publication fails so a partial tree can be removed.
    std::vector<fs::path> readOnly;
#else
    // Staged directories initially permit all owner operations. Track
    // restrictive final modes before chmod so failed publication can remove
    // the private tree even if allocation fails during later restoration.
    std::vector<fs::path> restrictedDirs;
#endif
public:
    fs::path dir;
    explicit Stage(const fs::path& to):dest(native::outputPath(to)){
        if(dest.empty()||fs::exists(fs::symlink_status(dest)))
            throw Error("输出路径已存在，请选新位置");
        dir=native::temporary(dest.parent_path());
    }
    Stage(const Stage&)=delete;
    Stage& operator=(const Stage&)=delete;
    ~Stage(){
        try{
            if(!dir.empty()){
#ifndef _WIN32
                // Path component ordering puts parents before their descendants.
                // Only touch private staged paths, never paths after publication.
                std::sort(restrictedDirs.begin(),restrictedDirs.end());
                for(const auto& path:restrictedDirs)::chmod(path.c_str(),0700);
#endif
                native::removeStage(dir);
            }
        }catch(...){ /* best effort, including during allocation failures */ }
    }
    fs::path child(const std::string& name)const{return native::child(dir,name);}
    void makeDirectory(const std::string& name)const{
        if(!native::makeDirectory(child(name)))throw Error("目录冲突："+name);
    }
    void finishFile(Output& file,[[maybe_unused]] const fs::path& path,uint32_t mode){
#ifdef _WIN32
        if(!(mode&0222))readOnly.push_back(path);
#else
        if(::fchmod(file.value,mode_t(mode&0777)))throw Error("文件权限写入失败");
#endif
        file.finish();
    }
    bool directoryMode(const std::string& name,uint32_t mode){
#ifdef _WIN32
        if(!(mode&0222))readOnly.push_back(child(name));
        return true;
#else
        auto path=child(name);
        const bool restricted=(mode&0700)!=0700;
        if(restricted)restrictedDirs.push_back(path);
        if(::chmod(path.c_str(),mode_t(mode&0777))==0)return true;
        if(restricted)restrictedDirs.pop_back();
        return false;
#endif
    }
    void commit(const fs::path& source){
#ifdef _WIN32
        size_t changed=0;
        for(const auto& p:readOnly){
            if(!SetFileAttributesW(p.c_str(),FILE_ATTRIBUTE_READONLY))break;
            ++changed;
        }
        if(changed!=readOnly.size()||!native::publish(source,dest)){
            const auto code=GetLastError();
            const char* why=changed!=readOnly.size()?"设置只读属性失败":"发布失败，检查目标路径和权限";
            while(changed)SetFileAttributesW(readOnly[--changed].c_str(),FILE_ATTRIBUTE_NORMAL);
            throw Error(std::string(why)+"（Windows "+std::to_string(code)+"）");
        }
#else
        if(!native::publish(source,dest))throw Error("发布失败，目标已存在或权限不足");
#endif
        if(source==dir)dir.clear();
    }
};

inline void writeNew(const fs::path& path,const std::vector<uint8_t>& data){
    Stage stage(path);
    auto file=stage.dir/"image";
    Output out(file,0644);
    out.write(data);
    out.finish();
    stage.commit(file);
}
}
