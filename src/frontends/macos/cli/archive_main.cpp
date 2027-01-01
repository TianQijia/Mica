#include "../../cli/commands.hpp"
#if defined(MICA_METAL) || defined(MICA_GSC_CPU)
#include "../../cli/gsc_commands.hpp"
#endif

int main(int argc,char** argv){
#if defined(MICA_METAL) || defined(MICA_GSC_CPU)
    if (auto result = mica::gsc::route(argc, argv)) return *result;
#endif
    return shpack_main(argc,argv);
}
