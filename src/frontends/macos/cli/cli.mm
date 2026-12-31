// Independent command-line entry point for the same codec used by the app.
#import <Foundation/Foundation.h>
#include "../../cli/commands.hpp"
int main(int argc,const char** argv) {
    @autoreleasepool { return sh_cli(argc,argv); }
}
