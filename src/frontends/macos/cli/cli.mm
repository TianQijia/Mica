// Independent command-line entry point for the same codec used by the app.
#import <Foundation/Foundation.h>
#include "../../cli/commands.hpp"
#if defined(MICA_METAL) || defined(MICA_GSC_CPU)
#include "../../cli/gsc_commands.hpp"
#endif

int main(int argc,const char** argv) {
    @autoreleasepool {
#if defined(MICA_METAL) || defined(MICA_GSC_CPU)
        if (auto result = mica::gsc::route(argc, argv)) return *result;
#endif
        return sh_cli(argc,argv);
    }
}
