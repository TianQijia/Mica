// All CLIs use UTF-8 internally, including when redirected into a GUI pipe.
#include "../../cli/commands.hpp"
#include "../../../engine/gpu/d3d11/gpu_windows.hpp"
#if defined(MICA_GSC_CPU) || defined(MICA_CUDA)
#include "../../cli/gsc_commands.hpp"
#endif
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fcntl.h>
#include <io.h>

namespace {
bool isConsole(DWORD stream) {
    DWORD mode=0;
    const HANDLE h=GetStdHandle(stream);
    return h && h!=INVALID_HANDLE_VALUE && GetConsoleMode(h,&mode)!=0;
}
std::atomic<UINT> savedCodePage{0};
BOOL WINAPI restoreCodePage(DWORD) {
    const UINT cp=savedCodePage.load(std::memory_order_acquire);
    if(cp)SetConsoleOutputCP(cp);
    return FALSE;
}
struct Console {
    UINT previous=GetConsoleOutputCP();
    bool changed=previous && previous!=CP_UTF8 &&
                 (isConsole(STD_OUTPUT_HANDLE)||isConsole(STD_ERROR_HANDLE)) &&
                 SetConsoleOutputCP(CP_UTF8);
    Console(){
        if(changed){
            savedCodePage.store(previous,std::memory_order_release);
            SetConsoleCtrlHandler(restoreCodePage,TRUE);
        }
    }
    ~Console(){
        if(changed){
            std::fflush(nullptr);
            SetConsoleCtrlHandler(restoreCodePage,FALSE);
            savedCodePage.store(0,std::memory_order_release);
            SetConsoleOutputCP(previous);
        }
    }
};
}

int wmain(int argc,wchar_t** argv) {
    Console console;
    _setmode(_fileno(stdout),_O_BINARY);
    _setmode(_fileno(stderr),_O_BINARY);
    try {
        std::vector<std::string> utf8;
        utf8.reserve(argc);
        for(int i=0;i<argc;++i)utf8.push_back(std::filesystem::path(argv[i]).u8string());
#ifdef MICA_UNIFIED
        return mica::gsc::unifiedMain(std::move(utf8));
#else
#if defined(MICA_GSC_CPU) || defined(MICA_CUDA)
        if(auto result=mica::gsc::route(utf8))return *result;
#endif
#ifdef MICA_ARCHIVE
        std::vector<char*> args;
#else
        if(argc==2 && utf8[1]=="--devices"){
            std::puts(shp::gpuDevices().c_str());
            return 0;
        }
        std::vector<const char*> args;
#endif
        for(auto& s:utf8)args.push_back(s.data());
        args.push_back(nullptr);
#ifdef MICA_ARCHIVE
        return shpack_main(argc,args.data());
#else
        return sh_cli(argc,args.data());
#endif
#endif
    }catch(const std::exception& error){
        std::fprintf(stderr,"%s\n",error.what());
        return 1;
    }
}
