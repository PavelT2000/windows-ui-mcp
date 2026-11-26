#include "display_layout.h"

#include <algorithm>
#include <stdexcept>

namespace desktop_detail {
namespace {

BOOL CALLBACK collect_monitor(HMONITOR, HDC, LPRECT rect, LPARAM data) {
    auto* monitors = reinterpret_cast<std::vector<RECT>*>(data);
    try {
        monitors->push_back(*rect);
        return TRUE;
    } catch (...) {
        return FALSE;
    }
}

}  // namespace

RECT virtual_screen() {
    const int x = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    return {x, y, x + GetSystemMetrics(SM_CXVIRTUALSCREEN), y + GetSystemMetrics(SM_CYVIRTUALSCREEN)};
}

std::vector<RECT> collect_monitors() {
    std::vector<RECT> monitors;
    if (!EnumDisplayMonitors(nullptr, nullptr, collect_monitor, reinterpret_cast<LPARAM>(&monitors))) {
        throw std::runtime_error("Unable to enumerate desktop monitors.");
    }
    std::sort(monitors.begin(), monitors.end(), [](const RECT& a, const RECT& b) {
        return a.left == b.left ? a.top < b.top : a.left < b.left;
    });
    return monitors;
}

}  // namespace desktop_detail
