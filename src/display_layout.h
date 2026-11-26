#pragma once

#include <vector>
#include <windows.h>

namespace desktop_detail {
RECT virtual_screen();
std::vector<RECT> collect_monitors();
}
