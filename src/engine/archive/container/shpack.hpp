#pragma once
#include "jobs.hpp"
#include "../../image/services/modes.hpp"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace shp {
struct Options {
    bool forceShc=false,fast=false,layers=true,dict=true,gpu=true,gpuZstd=false,maximum=false,crossImage=false;
    unsigned seconds=60,jobs=shjobs::automatic();
    shmode::Id codec=shmode::Auto;
    bool canTrain(std::uint32_t w,std::uint32_t h)const;
};

struct EncodingReport {
    std::vector<std::string> notes;
    double spent=0,gpuTime=0;
    std::uint32_t gpuDiffs=0,gpuFits=0,zstdTrials=0,zstdWins=0;
};
struct PackReport {
    EncodingReport encoding;
    std::uint64_t original,packed;
    std::size_t entries,encodedImages,smallerPlain,kept;
    std::map<std::string,int> codecs;
};
struct OptimizeReport {
    EncodingReport encoding;
    std::uint64_t before,after;
    std::size_t improved;
};

// Return a report only after verification and publication. Extraction and
// verification share a decoder and return the number of regular files.
PackReport pack(std::filesystem::path destination,std::vector<std::filesystem::path> sources,Options options);
OptimizeReport optimize(const std::filesystem::path& source,const std::filesystem::path& destination,Options options);
std::size_t unpack(const std::filesystem::path& source,const std::filesystem::path& destination,
                   const std::string& selection,unsigned jobs);
std::size_t verify(const std::filesystem::path& source,unsigned jobs);
}
