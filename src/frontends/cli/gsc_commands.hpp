#pragma once
#include <optional>
#include <string>
#include <vector>
namespace mica::gsc {
#ifdef MICA_METAL
inline constexpr auto backend = "Metal";
inline constexpr auto packFlag = "--metal";
#else
inline constexpr auto backend = "CUDA";
inline constexpr auto packFlag = "--cuda";
#endif
// A disengaged result leaves the original command-line parser in charge.
std::optional<int> route(const std::vector<std::string>& arguments);
#ifdef MICA_METAL
std::optional<int> route(int argc, const char* const* argv);
#endif
#ifdef MICA_ARCHIVE
int archiveMain(const std::vector<std::string>& arguments);
#endif
}
