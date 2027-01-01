#pragma once
#include <windows.h>
#include <filesystem>
#include <vector>

namespace mica::win2 {
// Call on the owning STA thread. Cancellation returns an empty result.
std::vector<std::filesystem::path> chooseInputs(HWND owner, bool folders, bool multiple,
                                                bool imagesOnly = false);
// The suggestion supplies the initial parent, name and optional file extension.
// No output is created here. The engine publishes it with exclusive semantics.
std::filesystem::path chooseOutput(HWND owner, const std::filesystem::path& suggestion, bool directory);
} // namespace mica::win2
