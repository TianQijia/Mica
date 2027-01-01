#pragma once
#include "../../common/windows_component.hpp"
#include <unicode/normalizer2.h>
#include <functional>

namespace shfile::native {
using PathKey = std::string;
using LessPath = std::less<PathKey>;

// The archive keeps the validated UTF-8 spelling. Detect case and canonical
// collisions before producing an archive another platform cannot extract.
inline PathKey pathKey(const std::filesystem::path& path) {
    UErrorCode status = U_ZERO_ERROR;
    const auto* nfd = icu::Normalizer2::getNFDInstance(status);
    if (U_FAILURE(status)) throw std::runtime_error("Cannot initialize Unicode path handling");
    auto name = icu::UnicodeString::fromUTF8(path.native());
    // Canonical caseless comparison is NFD(fold(NFD(name))). Folding
    // first can change combining characters (e.g. Greek U+0345) into
    // starters before canonical ordering, making equivalent names diverge.
    auto normalized = nfd->normalize(name, status);
    if (U_FAILURE(status) || normalized.isBogus())
        throw std::runtime_error("Cannot normalize GSA1 path");
    auto key = nfd->normalize(normalized.foldCase(), status);
    if (U_FAILURE(status) || key.isBogus()) throw std::runtime_error("Cannot normalize GSA1 path");
    PathKey bytes;
    key.toUTF8String(bytes);
    return bytes;
}
}
