#include "gpu.hpp"
#ifdef __linux__
#include "learn.hpp"
// Legacy GPU training targets Metal or D3D11. Its decoders do not train.
int shlearn::fit(const Bins&, Weight*, int, double&) { return 1; }
#endif
namespace shp {
bool gpuDelta(const Bytes&, Bytes&, bool&) { return false; }
const char* gpuDevice() { return ""; }
}
