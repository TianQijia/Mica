#pragma once
#include <string>
#include <vector>

namespace mica::cuda {
// argv includes the program name. Call for pack --cuda or a GSA1 input.
int archiveMain(const std::vector<std::string>& argv);
}
