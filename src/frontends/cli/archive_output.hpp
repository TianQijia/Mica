#pragma once
#include "../../engine/archive/container/shpack.hpp"

namespace shp::cli {
enum class Listing { Text,Json,Tsv };
void listArchive(const std::filesystem::path& source,Listing format);
void printReport(const PackReport& report,const Options& options);
void printReport(const OptimizeReport& report,const Options& options);
}
