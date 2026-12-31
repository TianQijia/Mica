#pragma once
#include <algorithm>
#include <thread>

namespace shjobs {
constexpr unsigned limit=8;
inline unsigned automatic(){
    return std::clamp(std::thread::hardware_concurrency()/2,1u,6u);
}
}
