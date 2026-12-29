#pragma once
#include <cstdint>
#include <vector>
// Each input row contains sixteen integer features, the desired residual
// and the local activity. Rows are pre-grouped by color plane and context.
namespace shlearn {
struct Row { int16_t x[16], target, activity; };
static_assert(sizeof(Row)==36);
constexpr unsigned contexts=96;
using Bins=std::vector<Row>[contexts];
struct Weight {int16_t w[16];};
int fit(const Bins& data, Weight* result, int rounds, double& gpuMS);
}
