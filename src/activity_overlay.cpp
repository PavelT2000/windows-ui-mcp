#include "activity_overlay.h"
#include "display_layout.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <future>
#include <iterator>
#include <vector>
#include <dwmapi.h>

namespace {

constexpr wchar_t border_class[] = L"WindowsMcpActivityBorder";
constexpr wchar_t pointer_class[] = L"WindowsMcpActivityPointer";
constexpr wchar_t controller_class[] = L"WindowsMcpActivityController";
constexpr UINT begin_call = WM_APP + 1;
constexpr UINT end_call = WM_APP + 2;
constexpr UINT set_pointer = WM_APP + 3;
constexpr UINT hide_all = WM_APP + 4;
constexpr UINT_PTR border_timer = 1;
constexpr UINT_PTR pointer_timer = 2;
constexpr UINT border_idle_ms = 20000;
constexpr UINT pointer_idle_ms = 4000;
constexpr int border_core = 4;
constexpr int border_glow = 14;
constexpr int pointer_size = 88;
constexpr int pointer_hotspot_x = 22;
constexpr int pointer_hotspot_y = 20;
constexpr DWORD visual_style = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE |
                               WS_EX_LAYERED | WS_EX_TRANSPARENT;

struct Color {
    double r, g, b;
};

struct Vec2 {
    double x, y;
};

LRESULT CALLBACK transparent_proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(window, message, w, l);
}

Color gradient_color(int x, int y, int width, int height) {
    const double u = width > 1 ? static_cast<double>(x) / (width - 1) : 0.0;
    const double v = height > 1 ? static_cast<double>(y) / (height - 1) : 0.0;
    constexpr Color tl{216, 255, 42};   // жёлто-лаймовый (#d8ff2a)
    constexpr Color tr{0, 229, 255};    // яркий бирюзовый (#00e5ff)
    constexpr Color bl{0, 230, 118};    // изумрудно-зелёный (#00e676)
    constexpr Color br{29, 109, 255};   // насыщенный синий (#1d6dff)
    const auto mix = [u, v](double a, double b, double c, double d) {
        const double top = a + (b - a) * u;
        const double bottom = c + (d - c) * u;
        return top + (bottom - top) * v;
    };
    return {mix(tl.r, tr.r, bl.r, br.r), mix(tl.g, tr.g, bl.g, br.g), mix(tl.b, tr.b, bl.b, br.b)};
}

bool apply_gradient_border(HWND window, const RECT& frame) {
    const int width = frame.right - frame.left;
    const int height = frame.bottom - frame.top;
    if (width <= 0 || height <= 0) return false;
    HDC screen = GetDC(nullptr);
    HDC memory = screen ? CreateCompatibleDC(screen) : nullptr;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* raw = nullptr;
    HBITMAP bitmap = memory ? CreateDIBSection(screen, &info, DIB_RGB_COLORS, &raw, nullptr, 0) : nullptr;
    bool ok = false;
    if (bitmap && raw) {
        auto* pixels = static_cast<BYTE*>(raw);
        const auto put = [&](int x, int y) {
            const int d = std::min({x, y, width - 1 - x, height - 1 - y});
            int a = 0;
            if (d < border_core) {
                a = 250 - d * 5;
            } else {
                const double t = 1.0 - static_cast<double>(d - border_core + 1) / (border_glow - border_core + 1);
                a = static_cast<int>(220.0 * t * t + 0.5);
            }
            const Color c = gradient_color(x, y, width, height);
            BYTE* px = pixels + (static_cast<std::size_t>(y) * width + x) * 4;
            px[0] = static_cast<BYTE>((static_cast<int>(c.b + 0.5) * a + 127) / 255);
            px[1] = static_cast<BYTE>((static_cast<int>(c.g + 0.5) * a + 127) / 255);
            px[2] = static_cast<BYTE>((static_cast<int>(c.r + 0.5) * a + 127) / 255);
            px[3] = static_cast<BYTE>(a);
        };
        const int band = std::min(border_glow, std::min(width, height) / 2);
        for (int y = 0; y < band; ++y) {
            for (int x = 0; x < width; ++x) {
                put(x, y);
                put(x, height - 1 - y);
            }
        }
        for (int y = band; y < height - band; ++y) {
            for (int x = 0; x < band; ++x) {
                put(x, y);
                put(width - 1 - x, y);
            }
        }
        const HGDIOBJ previous = SelectObject(memory, bitmap);
        POINT dst{frame.left, frame.top};
        SIZE sz{width, height};
        POINT src{0, 0};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        ok = previous && previous != HGDI_ERROR &&
             UpdateLayeredWindow(window, screen, &dst, &sz, memory, &src, 0, &blend, ULW_ALPHA) != FALSE;
        if (previous && previous != HGDI_ERROR) SelectObject(memory, previous);
    }
    if (bitmap) DeleteObject(bitmap);
    if (memory) DeleteDC(memory);
    if (screen) ReleaseDC(nullptr, screen);
    return ok;
}

double polygon_sdf(double px, double py, const Vec2* v, std::size_t n) {
    double d2 = (px - v[0].x) * (px - v[0].x) + (py - v[0].y) * (py - v[0].y);
    double sign = 1.0;
    for (std::size_t i = 0, j = n - 1; i < n; j = i++) {
        const double ex = v[j].x - v[i].x;
        const double ey = v[j].y - v[i].y;
        const double wx = px - v[i].x;
        const double wy = py - v[i].y;
        const double denom = ex * ex + ey * ey;
        const double h = denom > 0.0 ? std::clamp((wx * ex + wy * ey) / denom, 0.0, 1.0) : 0.0;
        const double bx = wx - ex * h;
        const double by = wy - ey * h;
        d2 = std::min(d2, bx * bx + by * by);
        const bool c1 = py >= v[i].y;
        const bool c2 = py < v[j].y;
        const bool c3 = ex * wy > ey * wx;
        if ((c1 && c2 && c3) || (!c1 && !c2 && !c3)) sign = -sign;
    }
    return sign * std::sqrt(d2);
}

Color pointer_gradient(double px, double py) {
    const double t = std::clamp((px * 0.65 + py * 0.85) / 48.0, 0.0, 1.0);
    constexpr Color c0{228, 255, 48};   // жёлто-лаймовый (#e4ff30)
    constexpr Color c1{0, 235, 184};    // неоново-бирюзовый (#00ebb8)
    constexpr Color c2{59, 107, 255};   // насыщенный лазурно-синий (#3b6bff)
    const auto lerp = [](const Color& a, const Color& b, double k) -> Color {
        return {a.r + (b.r - a.r) * k, a.g + (b.g - a.g) * k, a.b + (b.b - a.b) * k};
    };
    return t < 0.48 ? lerp(c0, c1, t / 0.48) : lerp(c1, c2, (t - 0.48) / 0.52);
}

bool apply_pointer_bitmap(HWND window, const RECT& frame) {
    constexpr int size = pointer_size;
    constexpr Vec2 shape[]{
        {4.5, 4.5}, {4.5, 37.5}, {15.5, 29.0}, {22.0, 41.5},
        {29.0, 38.0}, {22.5, 25.8}, {35.5, 24.5},
    };
    constexpr double round_r = 4.2;
    constexpr double outline_w = 2.4;
    constexpr double glow_span = 17.0;

    HDC screen = GetDC(nullptr);
    HDC memory = screen ? CreateCompatibleDC(screen) : nullptr;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = size;
    info.bmiHeader.biHeight = -size;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* raw = nullptr;
    HBITMAP bitmap = memory ? CreateDIBSection(screen, &info, DIB_RGB_COLORS, &raw, nullptr, 0) : nullptr;
    bool ok = false;
    if (bitmap && raw) {
        auto* pixels = static_cast<BYTE*>(raw);
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                double sum_r = 0.0, sum_g = 0.0, sum_b = 0.0, sum_a = 0.0;
                for (int sy = 0; sy < 3; ++sy) {
                    for (int sx = 0; sx < 3; ++sx) {
                        const double px = (x + (sx + 0.5) / 3.0) - pointer_hotspot_x;
                        const double py = (y + (sy + 0.5) / 3.0) - pointer_hotspot_y;
                        const double d = polygon_sdf(px, py, shape, std::size(shape)) - round_r;
                        const Color grad = pointer_gradient(px, py);
                        double r = grad.r, g = grad.g, b = grad.b, a = 0.0;
                        if (d <= 0.0) {
                            const double sheen = std::clamp((-d) / 14.0, 0.0, 1.0) * 0.16;
                            r = grad.r + (255.0 - grad.r) * sheen;
                            g = grad.g + (255.0 - grad.g) * sheen;
                            b = grad.b + (255.0 - grad.b) * sheen;
                            a = 1.0;
                        } else if (d <= outline_w) {
                            r = 255.0; g = 255.0; b = 255.0; a = 0.98;
                        } else if (d < outline_w + glow_span) {
                            const double u = 1.0 - (d - outline_w) / glow_span;
                            a = 0.72 * u * u * u;
                        }
                        sum_r += r * a;
                        sum_g += g * a;
                        sum_b += b * a;
                        sum_a += a;
                    }
                }
                const double inv = 1.0 / 9.0;
                BYTE* px = pixels + (static_cast<std::size_t>(y) * size + x) * 4;
                const int alpha = std::clamp(static_cast<int>(sum_a * inv * 255.0 + 0.5), 0, 255);
                px[0] = static_cast<BYTE>(std::clamp(static_cast<int>(sum_b * inv + 0.5), 0, alpha));
                px[1] = static_cast<BYTE>(std::clamp(static_cast<int>(sum_g * inv + 0.5), 0, alpha));
                px[2] = static_cast<BYTE>(std::clamp(static_cast<int>(sum_r * inv + 0.5), 0, alpha));
                px[3] = static_cast<BYTE>(alpha);
            }
        }
        const HGDIOBJ previous = SelectObject(memory, bitmap);
        POINT dst{frame.left, frame.top};
        SIZE sz{size, size};
        POINT src{0, 0};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        ok = previous && previous != HGDI_ERROR &&
             UpdateLayeredWindow(window, screen, &dst, &sz, memory, &src, 0, &blend, ULW_ALPHA) != FALSE;
        if (previous && previous != HGDI_ERROR) SelectObject(memory, previous);
    }
    if (bitmap) DeleteObject(bitmap);
    if (memory) DeleteDC(memory);
    if (screen) ReleaseDC(nullptr, screen);
    return ok;
}

struct Visual {
    HWND window = nullptr;
    bool excluded = false;
};

Visual create_visual(HINSTANCE instance, const wchar_t* type, const RECT& frame, bool pointer) {
    const int width = frame.right - frame.left;
    const int height = frame.bottom - frame.top;
    const HWND window = CreateWindowExW(visual_style, type, nullptr, WS_POPUP,
        frame.left, frame.top, width, height, nullptr, nullptr, instance, nullptr);
    if (!window) return {};
    const bool painted = pointer ? apply_pointer_bitmap(window, frame) : apply_gradient_border(window, frame);
    if (!painted) {
        DestroyWindow(window);
        return {};
    }
    DWORD affinity = WDA_NONE;
    const bool excluded = SetWindowDisplayAffinity(window, WDA_EXCLUDEFROMCAPTURE) &&
                          GetWindowDisplayAffinity(window, &affinity) && affinity == WDA_EXCLUDEFROMCAPTURE;
    return {window, excluded};
}

struct OverlayState {
    HINSTANCE instance;
    std::vector<RECT> layout;
    std::vector<Visual> borders;
    Visual pointer;
    bool active = false;
    bool capturing = false;
    bool pointed = false;
    ULONGLONG border_until = 0;
    ULONGLONG pointer_until = 0;

    ~OverlayState() {
        clear_borders();
        if (pointer.window) DestroyWindow(pointer.window);
    }

    void clear_borders() {
        for (const auto& visual : borders) DestroyWindow(visual.window);
        borders.clear();
    }

    void refresh_layout() {
        const auto current = desktop_detail::collect_monitors();
        if (std::equal(current.begin(), current.end(), layout.begin(), layout.end(),
                       [](const RECT& a, const RECT& b) { return EqualRect(&a, &b) != FALSE; })) return;
        clear_borders();
        borders.reserve(current.size());
        for (const auto& frame : current) {
            const auto visual = create_visual(instance, border_class, frame, false);
            if (visual.window) borders.push_back(visual);
        }
        layout = current;
    }

    bool display(const Visual& visual, bool wanted) const {
        if (!visual.window) return false;
        const bool visible = wanted && (!capturing || visual.excluded);
        const bool was_visible = IsWindowVisible(visual.window) != FALSE;
        if (visible == was_visible) return false;
        ShowWindow(visual.window, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
        return capturing && was_visible;
    }

    void update() const {
        bool concealed = display(pointer, active && pointed);
        for (const auto& border : borders) concealed = display(border, active) || concealed;
        if (concealed) DwmFlush();
    }

    void place_pointer(LONG x, LONG y) {
        const LONG left = x - pointer_hotspot_x;
        const LONG top = y - pointer_hotspot_y;
        if (!pointer.window) {
            pointer = create_visual(instance, pointer_class,
                                    {left, top, left + pointer_size, top + pointer_size}, true);
        }
        if (!pointer.window) return;
        SetWindowPos(pointer.window, HWND_TOPMOST, left, top, 0, 0, SWP_NOACTIVATE | SWP_NOSIZE);
        pointed = true;
        update();
    }
};

LRESULT CALLBACK controller_proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) {
        const auto* setup = reinterpret_cast<const CREATESTRUCTW*>(l);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(setup->lpCreateParams));
        return TRUE;
    }
    auto* state = reinterpret_cast<OverlayState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!state) return DefWindowProcW(window, message, w, l);
    switch (message) {
        case begin_call:
            KillTimer(window, border_timer);
            state->border_until = 0;
            try { state->refresh_layout(); } catch (...) { /* The tools can run without an indicator. */ }
            state->active = true;
            state->capturing = w != 0;
            state->update();
            return 0;
        case end_call:
            state->capturing = false;
            state->border_until = GetTickCount64() + border_idle_ms;
            if (!SetTimer(window, border_timer, border_idle_ms, nullptr)) state->active = false;
            state->update();
            return 0;
        case set_pointer:
            state->place_pointer(static_cast<LONG>(w), static_cast<LONG>(l));
            state->pointer_until = GetTickCount64() + pointer_idle_ms;
            if (!SetTimer(window, pointer_timer, pointer_idle_ms, nullptr)) {
                state->pointed = false;
                state->update();
            }
            return 0;
        case hide_all:
            KillTimer(window, border_timer);
            KillTimer(window, pointer_timer);
            state->active = false;
            state->capturing = false;
            state->pointed = false;
            state->border_until = 0;
            state->pointer_until = 0;
            state->update();
            return 0;
        case WM_TIMER:
            if (w == border_timer && state->border_until != 0 && GetTickCount64() >= state->border_until) {
                KillTimer(window, border_timer);
                state->active = false;
                state->update();
            }
            if (w == pointer_timer && GetTickCount64() >= state->pointer_until) {
                KillTimer(window, pointer_timer);
                state->pointed = false;
                state->update();
            }
            return 0;
        case WM_CLOSE:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

void register_class(HINSTANCE instance, const wchar_t* name, WNDPROC proc, HBRUSH brush = nullptr) {
    WNDCLASSW window{};
    window.hInstance = instance;
    window.lpszClassName = name;
    window.lpfnWndProc = proc;
    window.hbrBackground = brush;
    RegisterClassW(&window);
}

void run_overlay(std::promise<HWND> ready) {
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    register_class(instance, border_class, transparent_proc);
    register_class(instance, pointer_class, transparent_proc);
    register_class(instance, controller_class, controller_proc);
    {
        OverlayState state{instance, {}, {}, {}};
        const HWND controller = CreateWindowExW(0, controller_class, nullptr, 0,
            0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, &state);
        ready.set_value(controller);
        if (controller) {
            MSG message{};
            while (GetMessageW(&message, nullptr, 0, 0) > 0) DispatchMessageW(&message);
            DestroyWindow(controller);
        }
    }
    UnregisterClassW(border_class, instance);
    UnregisterClassW(pointer_class, instance);
    UnregisterClassW(controller_class, instance);
}

}  // namespace

ActivityOverlay::ActivityOverlay() {
    std::promise<HWND> ready;
    auto controller = ready.get_future();
    thread_ = std::thread(run_overlay, std::move(ready));
    controller_ = controller.get();
}

ActivityOverlay::~ActivityOverlay() {
    if (controller_) SendMessageW(controller_, WM_CLOSE, 0, 0);
    thread_.join();
}

void ActivityOverlay::show_pointer(POINT target) const {
    if (!controller_) return;
    POINT start{target.x - 140, target.y + 90};
    if (has_pointer_) {
        start = last_pointer_;
    } else {
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (const HMONITOR mon = MonitorFromPoint(target, MONITOR_DEFAULTTONEAREST);
            mon && GetMonitorInfoW(mon, &info)) {
            const double cx = (info.rcMonitor.left + info.rcMonitor.right) * 0.5;
            const double cy = (info.rcMonitor.top + info.rcMonitor.bottom) * 0.5;
            const double vx = cx - target.x;
            const double vy = cy - target.y;
            const double len = std::hypot(vx, vy);
            if (len > 1.0) {
                const double step = std::min(220.0, len);
                start = {target.x + static_cast<LONG>(std::lround(vx / len * step)),
                         target.y + static_cast<LONG>(std::lround(vy / len * step))};
            }
        }
    }
    const double dx = static_cast<double>(target.x - start.x);
    const double dy = static_cast<double>(target.y - start.y);
    const double dist = std::hypot(dx, dy);
    if (dist >= 4.0) {
        SendMessageW(controller_, set_pointer, static_cast<WPARAM>(start.x), static_cast<LPARAM>(start.y));
        const double duration_ms = std::clamp(420.0 + dist * 0.25, 460.0, 720.0);
        const double nx = -dy / dist;
        const double ny = dx / dist;
        const double bend = std::min(55.0, dist * 0.11);
        const auto began = std::chrono::steady_clock::now();
        for (;;) {
            if (FAILED(DwmFlush())) Sleep(14);
            const double elapsed = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - began).count();
            const double t = std::clamp(elapsed / duration_ms, 0.0, 1.0);
            if (t >= 1.0) break;
            const double ease = t < 0.5
                ? 4.0 * t * t * t
                : 1.0 - std::pow(-2.0 * t + 2.0, 3.0) * 0.5;
            const double arc = std::sin(3.14159265358979323846 * ease) * bend;
            const LONG px = start.x + static_cast<LONG>(std::lround(dx * ease + nx * arc));
            const LONG py = start.y + static_cast<LONG>(std::lround(dy * ease + ny * arc));
            SendMessageW(controller_, set_pointer, static_cast<WPARAM>(px), static_cast<LPARAM>(py));
        }
    }
    SendMessageW(controller_, set_pointer, static_cast<WPARAM>(target.x), static_cast<LPARAM>(target.y));
    last_pointer_ = target;
    has_pointer_ = true;
}

void ActivityOverlay::hide() const {
    has_pointer_ = false;
    if (controller_) SendMessageW(controller_, hide_all, 0, 0);
}

void ActivityOverlay::begin(bool captures_screen) const {
    if (controller_) SendMessageW(controller_, begin_call, captures_screen, 0);
}

void ActivityOverlay::end() const {
    if (controller_) SendMessageW(controller_, end_call, 0, 0);
}

ActivityOverlay::Call::Call(const ActivityOverlay& overlay, bool captures_screen) : overlay_(overlay) {
    overlay_.begin(captures_screen);
}

ActivityOverlay::Call::~Call() { overlay_.end(); }
