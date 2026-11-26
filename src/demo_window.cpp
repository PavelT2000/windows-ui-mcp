#include "demo_window.h"

void activate_demo_window(HWND window) {
    if (GetForegroundWindow() == window) return;
    if (IsIconic(window)) ShowWindowAsync(window, SW_RESTORE);
    SetForegroundWindow(window);
    for (int attempt = 0; GetForegroundWindow() != window && attempt < 5; ++attempt) Sleep(20);
    if (GetForegroundWindow() == window) return;

    // Поднимаем только известное окно и проверяем попадание перед активацией щелчком.
    const bool topmost = (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    constexpr UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
    if (!SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, flags)) return;
    Sleep(100);
    RECT client{}, outer{};
    if (GetClientRect(window, &client) && GetWindowRect(window, &outer)) {
        POINT origin{};
        if (ClientToScreen(window, &origin)) {
            POINT preferred{origin.x + client.right / 2, origin.y + client.bottom / 2};
            if (origin.y - outer.top > 14) preferred.y = outer.top + (origin.y - outer.top) / 2;
            const POINT candidates[]{preferred,
                                     {origin.x + client.right / 4, origin.y + client.bottom / 3},
                                     {origin.x + client.right * 3 / 4, origin.y + client.bottom / 3}};
            for (const auto point : candidates) {
                if (GetAncestor(WindowFromPoint(point), GA_ROOT) != window ||
                    !SetCursorPos(point.x, point.y)) continue;
                POINT cursor{};
                if (!GetCursorPos(&cursor) || cursor.x != point.x || cursor.y != point.y ||
                    GetAncestor(WindowFromPoint(cursor), GA_ROOT) != window) continue;
                INPUT click[2]{};
                click[0].type = click[1].type = INPUT_MOUSE;
                click[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
                click[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
                SendInput(2, click, sizeof(INPUT));
                for (int attempt = 0; GetForegroundWindow() != window && attempt < 20; ++attempt) Sleep(25);
                break;
            }
        }
    }
    if (!topmost) SetWindowPos(window, HWND_NOTOPMOST, 0, 0, 0, 0, flags);
}
