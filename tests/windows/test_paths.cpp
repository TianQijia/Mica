#include "../../src/engine/platform/windows/archive_io.hpp"
#include <cassert>

// Pure lexical checks. No share, drive or server is opened.
int main(){
    using shfile::native::absolutePath;
    using shfile::native::extended;
    const auto file=LR"(\\server\share\资料\file.png)";
    for(auto name : {LR"(\\server\share\\资料\file.png)",
                     LR"(\\?\unc\server\share\..\资料\.\file.png)",
                     LR"(\\server\share\a\\b\..\..\..\资料\file.png\)",
                     LR"(\\server\share\\\资料\\file.png)"}){
        const auto path=absolutePath(name);
        assert(path.native()==file);
        assert(absolutePath(extended(path))==path);
    }
    assert(absolutePath(LR"(\\server\share\..\..\)").native()==LR"(\\server\share)");
    assert(absolutePath(LR"(\\server\share)").native()==LR"(\\server\share)");
    for(auto invalid : {LR"(\\server)",LR"(\\server\)",LR"(\\server\.)",LR"(\\server\..)",
                        LR"(\\?\UNC\)",LR"(\\?\unc\server)",LR"(\\.\NUL)"}){
        bool rejected=false;
        try{(void)absolutePath(invalid);}
        catch(const std::runtime_error&){rejected=true;}
        assert(rejected);
    }
}
