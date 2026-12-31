#pragma once
#include <optional>
#include <string>
#include <vector>
namespace mica::cuda {
// A disengaged result leaves the original command-line parser in charge.
std::optional<int> route(const std::vector<std::string>& arguments);
#ifdef MICA_ARCHIVE
int archiveMain(const std::vector<std::string>& arguments);
#endif
}
