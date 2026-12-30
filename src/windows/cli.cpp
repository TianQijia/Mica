// Both CLIs use UTF-8 internally, including when redirected into a GUI pipe.
#include "gpu_windows.hpp"
#include <windows.h>
#include <cstdio>
#include <filesystem>
#include <fcntl.h>
#include <io.h>

#ifdef MICA_ARCHIVE
int shpack_main(int,char**);
#else
extern "C" int sh_cli(int,const char**);
#endif

namespace {
struct Console {
    UINT previous=GetConsoleOutputCP();
    bool changed=previous && previous!=CP_UTF8 &&
                 (_isatty(_fileno(stdout))||_isatty(_fileno(stderr))) && SetConsoleOutputCP(CP_UTF8);
    ~Console(){
        if(changed){std::fflush(nullptr);SetConsoleOutputCP(previous);}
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
    }catch(const std::exception& error){
        std::fprintf(stderr,"%s\n",error.what());
        return 1;
    }
}
