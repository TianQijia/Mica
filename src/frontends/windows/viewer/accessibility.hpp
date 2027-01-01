#pragma once
#include <windows.h>
#include <functional>
#include <vector>

namespace mica::win2 {
struct Hit;
class Accessibility {
    struct Provider;
    Provider* provider = nullptr;
    bool destroyed = false;
public:
    Accessibility() = default;
    Accessibility(const Accessibility&) = delete;
    Accessibility& operator=(const Accessibility&) = delete;
    ~Accessibility() { clear(); }
    LRESULT object(HWND window, WPARAM wp, LPARAM lp, const std::vector<Hit>& hits, float scale,
                   int keyboard, const std::function<void(int, size_t)>& invoke);
    void update(const std::vector<Hit>& hits, float scale, int keyboard);
    void clear();
};
} // namespace mica::win2
