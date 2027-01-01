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

enum class ImageMode { original, pixels };

struct ImageResult {
    Inspection info; // GSC header, regardless of direction
    ImageMode mode = ImageMode::original;
    std::string extension; // suggested unpack extension, including ".png" for pixels
    Backend backend = Backend::cpu; // actual backend, CPU for host-only records
    Wide inputBytes = 0, outputBytes = 0; // verify writes zero bytes
    U channels = 0; // raster-only records
    Wide fits = 0, samples = 0, nonzero = 0; // SPD2 fitting counters
};

// Disk operations publish a new file atomically. The output limit used by
// readOriginal and preview does not apply. Pixels mode accepts only PNG.
ImageResult packImage(const std::filesystem::path& input, const std::filesystem::path& output,
                      const ReadOptions& options = {}, ImageMode mode = ImageMode::original,
                      bool fast = false);
ImageResult unpackImage(const std::filesystem::path& input, const std::filesystem::path& output,
                        const ReadOptions& options = {});
ImageResult verifyImage(const std::filesystem::path& input, const ReadOptions& options = {});

struct BatchResult {
    size_t count, recipes, jpeg, stored;
    Backend backend;
};
// Each batch publishes one new directory only after all files succeed.
BatchResult packDirectory(const std::filesystem::path& input, const std::filesystem::path& output,
                          const ReadOptions& options = {}, ImageMode mode = ImageMode::original,
                          bool fast = false);
// Explicit queue, preserving order. Reject missing, unsupported or colliding
// inputs before staging. Each file contributes its basename.
BatchResult packImages(const std::vector<std::filesystem::path>& inputs, const std::filesystem::path& output,
                       const ReadOptions& options = {}, ImageMode mode = ImageMode::original,
                       bool fast = false);
BatchResult unpackDirectory(const std::filesystem::path& input, const std::filesystem::path& output,
                            const ReadOptions& options = {});
} // namespace mica::gsc
