#pragma once
#include "viewer.hpp"
#include <filesystem>
#include <optional>
#include <string>

namespace mica::gsc {
// Values are declared by the header only. Zero dimensions mean unknown.
// For source records original is the source file length. For FRAME it is
// the decoded raster/byte length and there is no original file digest.
struct Inspection {
    std::string record; // SRC1, BMP1, TIF1, IMG1 or FRAME
    std::string extension; // original file extension, empty for FRAME
    std::string sha256; // declared digest only, empty for FRAME
    U headerBytes = 0, packed = 0, original = 0, payload = 0;
    U width = 0, height = 0;
    U method = 0; // source method or FRAME mode
    bool hasOriginal() const { return !extension.empty(); }
};

// Read exactly the 44 or 68 byte header, without opening a codec or
// validating content. JSON includes contentVerified=false and uses null
// for unknown dimensions, extension or digest.
Inspection inspect(const std::filesystem::path& path);
// Dispatch helper. Only a missing GSC1 signature returns nullopt.
std::optional<Inspection> tryInspect(const std::filesystem::path& path);
std::string inspectJson(const Inspection& info);

// Restore and verify an exact source, or throw for raster-only records.
Bytes readOriginal(const std::filesystem::path& path, const ReadOptions& options = {});
// Prefer displayable RGB(A)8. Otherwise return verified original bytes
// for a native in-memory image decoder. Decoding errors are propagated.
Preview preview(const std::filesystem::path& path, const ReadOptions& options = {});
} // namespace mica::gsc
