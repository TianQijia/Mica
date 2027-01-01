#pragma once
#include "../../common/windows_component.hpp"
#include <CoreFoundation/CoreFoundation.h>
#include <functional>
#include <memory>
#include <type_traits>
#include <vector>

namespace shfile::native {
// Preserve the original UTF-8 path in the archive. Only the collision key
// is folded so case or canonical-equivalent names cannot alias on APFS.
using PathKey = std::vector<UniChar>;
using LessPath = std::less<PathKey>;
inline PathKey pathKey(const std::filesystem::path& path) {
    const auto& text = path.native();
    auto raw = CFStringCreateMutable(kCFAllocatorDefault, 0);
    if (!raw) throw std::bad_alloc();
    std::unique_ptr<std::remove_pointer_t<CFMutableStringRef>, decltype(&CFRelease)> owned(raw, CFRelease);
    CFStringAppendCString(raw, text.c_str(), kCFStringEncodingUTF8);
    // Normalize before folding too: combining U+0345 folds to a starter.
    CFStringNormalize(raw, kCFStringNormalizationFormD);
    CFStringFold(raw, kCFCompareCaseInsensitive, nullptr);
    CFStringNormalize(raw, kCFStringNormalizationFormD);
    const auto length = CFStringGetLength(raw);
    PathKey result(static_cast<size_t>(length));
    CFStringGetCharacters(raw, CFRangeMake(0, length), result.data());
    return result;
}
}
