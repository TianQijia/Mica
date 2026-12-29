#pragma once
#include <cstdint>
#include <vector>

// Accept 256 KiB..2 MiB, level 1..19. On failure out is unchanged.
// Every successful frame has already been decoded and compared on the CPU.
bool metalZstd(const std::vector<uint8_t>& input, std::vector<uint8_t>& out, int level);
