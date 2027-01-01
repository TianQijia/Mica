// Exercise just the CUDA device interface in a build where a higher-level
// selector has already chosen the GPU, overriding MICA_GPU=cpu.
#include "../../src/engine/gpu/cuda/runtime/driver.hpp"
#include <iostream>

int main() {
    using namespace mica::gsc;
    try {
        Context ctx;
        const int index = ctx.findDevice();
        check(index >= 0 && ctx.cards.at(index).supported(), "No matching device");
        check(ctx.selected == -1 && !ctx.allocated && !ctx.native && !ctx.ptx && !ctx.totalBytes,
              "Device discovery unexpectedly opened the context");
        ctx.open();
        check(ctx.selected == index && (ctx.native || ctx.ptx) && ctx.totalBytes,
              "Selected device differs from probe");
        std::cout << ctx.cards[index].name << " discovery and module load passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
