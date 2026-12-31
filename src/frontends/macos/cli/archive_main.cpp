#include "../../cli/commands.hpp"
#ifdef MICA_METAL
#include "../../cli/gsc_commands.hpp"
#endif

int main(int argc,char** argv){
#ifdef MICA_METAL
    if (auto result = mica::gsc::route(argc, argv)) return *result;
#endif
    return shpack_main(argc,argv);
}
