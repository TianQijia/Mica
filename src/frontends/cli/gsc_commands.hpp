#pragma once
#include "../../engine/gpu/common/runtime/backend.hpp"
#include <optional>
#include <string>
#include <vector>
namespace mica::gsc {
// A disengaged result leaves the original command-line parser in charge.
std::optional<int> route(const std::vector<std::string>& arguments);
std::optional<int> route(int argc, const char* const* argv);
#ifdef MICA_UNIFIED
int unifiedMain(std::vector<std::string> arguments);
#endif
#if defined(MICA_ARCHIVE) || defined(MICA_UNIFIED)
int archiveMain(const std::vector<std::string>& arguments,Backend selection);
#endif
}
