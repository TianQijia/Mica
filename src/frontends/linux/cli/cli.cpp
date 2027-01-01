// Linux argv and archived names are UTF-8. The GSC router leaves legacy
// commands untouched, including on machines without an NVIDIA driver.
#include "../../cli/commands.hpp"
#if defined(MICA_GSC_CPU) || defined(MICA_CUDA)
#include "../../cli/gsc_commands.hpp"
#endif
#include <cstdio>
#include <exception>
#include <vector>

int main(int argc, char** argv) {
    try {
#ifdef MICA_UNIFIED
        return mica::gsc::unifiedMain({argv, argv + argc});
#else
#if defined(MICA_GSC_CPU) || defined(MICA_CUDA)
        const std::vector<std::string> args(argv, argv + argc);
        if (auto status = mica::gsc::route(args)) return *status;
#endif
#ifdef MICA_ARCHIVE
        return shpack_main(argc, argv);
#else
        std::vector<const char*> view(argv, argv + argc + 1);
        return sh_cli(argc, view.data());
#endif
#endif
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
