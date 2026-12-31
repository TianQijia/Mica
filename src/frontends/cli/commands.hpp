#pragma once

// Platform launchers provide UTF-8 arguments and own the process entry point.
extern "C" int sh_cli(int argc,const char** argv);
int shpack_main(int argc,char** argv);
