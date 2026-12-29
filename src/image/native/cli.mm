// Independent command-line entry point for the same codec used by the app.
#import <Foundation/Foundation.h>
extern "C" int sh_cli(int argc, const char** argv);
int main(int argc,const char** argv) {
    @autoreleasepool { return sh_cli(argc,argv); }
}
