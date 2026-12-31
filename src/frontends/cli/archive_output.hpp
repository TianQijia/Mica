#pragma once
#include "../../engine/archive/container/shpack.hpp"
#include <array>
#include <cstdint>
#include <string>

namespace shp {
std::string hex(const std::array<std::uint8_t,32>& hash);
std::string quoted(const std::string& value);
unsigned number(const std::string& argument, unsigned limit);
}

namespace shp::cli {
enum class Listing { Text,Json,Tsv };
void listArchive(const std::filesystem::path& source,Listing format);
void printReport(const PackReport& report,const Options& options);
void printReport(const OptimizeReport& report,const Options& options);
}
