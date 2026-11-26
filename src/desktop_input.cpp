#include "desktop_internal.h"

#include <cstdlib>
#include <vector>

using namespace desktop_detail;

namespace {

std::wstring utf16(std::string_view text) {
    if (text.empty() || text.size() > 4096) {
        throw std::runtime_error("Text must contain 1 to 1024 UTF-16 units.");
    }
    const auto size = static_cast<int>(text.size());
    const int units = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, nullptr, 0);
    if (units == 0 || units > 1024 || text.find('\0') != std::string_view::npos) {
        throw std::runtime_error("Text must contain 1 to 1024 UTF-16 units and no NUL.");
    }
    std::wstring result(units, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, result.data(), units);
    return result;
}

void send_inputs(INPUT* events, UINT count) {
    if (SendInput(count, events, sizeof(INPUT)) != count) {
        throw std::runtime_error("Windows did not accept all input events.");
    }
}

INPUT keyboard_input(WORD key, WORD scan, DWORD flags) {
    INPUT event{};
    event.type = INPUT_KEYBOARD;
    event.ki.wVk = key;
    event.ki.wScan = scan;
    event.ki.dwFlags = flags;
    return event;
}

LONG absolute_coordinate(LONG pixel, LONG origin, LONG extent) {
    // Берём середину интервала нормализованных координат нужного пикселя.
    return static_cast<LONG>(((std::int64_t(pixel) - origin) * 65536 + 32768) / extent);
}

LONG frame_pixel(int image_pixel, LONG frame_extent, LONG image_extent) {
    // Центр полосы физических пикселей, представленной одним пикселем PNG.
    return static_cast<LONG>(((2 * std::int64_t(image_pixel) + 1) * frame_extent) / (2 * image_extent));
}

}  // namespace

ClickResult Desktop::click_element(const std::string& snapshot_id, const std::string& element_id,
                                   const std::function<void(POINT)>& on_aim) {
    auto& s = *state_;
    s.validate(snapshot_id);
    s.require_window_snapshot();
    const auto entry = s.invokable.find(element_id);
    if (entry == s.invokable.end()) {
        throw std::runtime_error("The element has no Invoke action. Use a new snapshot or a coordinate click.");
    }
    BOOL enabled = FALSE, offscreen = TRUE;
    int pid = 0;
    RECT rect{}, overlap{};
    auto* element = entry->second.get();
    if (FAILED(element->get_CurrentIsEnabled(&enabled)) || !enabled ||
        FAILED(element->get_CurrentIsOffscreen(&offscreen)) || offscreen ||
        FAILED(element->get_CurrentProcessId(&pid)) || static_cast<DWORD>(pid) != s.window_pid ||
        FAILED(element->get_CurrentBoundingRectangle(&rect)) || !IntersectRect(&overlap, &rect, &s.frame)) {
        throw std::runtime_error("The element is no longer a visible, enabled control in this window.");
    }
    auto pattern = invoke_pattern(element);
    if (!pattern) throw std::runtime_error("The element no longer supports Invoke.");
    const POINT center{overlap.left + (overlap.right - overlap.left) / 2,
                       overlap.top + (overlap.bottom - overlap.top) / 2};
    if (on_aim) on_aim(center);
    s.validate(snapshot_id);
    s.snapshot_id.clear();
    check(pattern->Invoke(), "Invoke");
    return {{{"performed", true}, {"mode", "uia_invoke"}, {"element_id", element_id}}, center};
}

ClickResult Desktop::click_point(const std::string& snapshot_id, int x, int y,
                                 const std::function<void(POINT)>& on_aim) {
    auto& s = *state_;
    s.validate(snapshot_id);
    if (s.image.cx <= 0 || s.image.cy <= 0) throw std::runtime_error("A coordinate click requires an image snapshot.");
    if (s.frame.right <= s.frame.left || s.frame.bottom <= s.frame.top) {
        throw std::runtime_error("Snapshot frame is empty. Take a new snapshot.");
    }
    if (x < 0 || y < 0 || x >= s.image.cx || y >= s.image.cy) {
        throw std::runtime_error("Coordinates are outside the snapshot.");
    }
    const POINT point{
        s.frame.left + frame_pixel(x, s.frame.right - s.frame.left, s.image.cx),
        s.frame.top + frame_pixel(y, s.frame.bottom - s.frame.top, s.image.cy),
    };
    const HWND target = GetAncestor(WindowFromPoint(point), GA_ROOT);
    if (s.desktop_scope) {
        if (!target || !MonitorFromPoint(point, MONITOR_DEFAULTTONULL)) {
            throw std::runtime_error("The point is not on a visible desktop surface.");
        }
    } else if (target != s.window) {
        throw std::runtime_error("The point is covered or outside the foreground window.");
    }
    INPUT events[3]{};
    for (auto& event : events) event.type = INPUT_MOUSE;
    events[0].mi.dx = absolute_coordinate(point.x, s.screen.left, s.screen.right - s.screen.left);
    events[0].mi.dy = absolute_coordinate(point.y, s.screen.top, s.screen.bottom - s.screen.top);
    events[0].mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    events[1].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    events[2].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    if (on_aim) on_aim(point);
    s.validate(snapshot_id);
    if (GetAncestor(WindowFromPoint(point), GA_ROOT) != target) {
        throw std::runtime_error("The window at the click point changed. Take a new snapshot.");
    }
    POINT saved_cursor{};
    const bool restore_cursor = GetCursorPos(&saved_cursor) != FALSE;
    s.snapshot_id.clear();
    send_inputs(events, 3);
    if (restore_cursor && (std::abs(saved_cursor.x - point.x) > 4 || std::abs(saved_cursor.y - point.y) > 4)) {
        Sleep(25);
        POINT after{};
        if (GetCursorPos(&after) && std::abs(after.x - point.x) <= 6 && std::abs(after.y - point.y) <= 6) {
            SetCursorPos(saved_cursor.x, saved_cursor.y);
        }
    }
    return {{{"performed", true}, {"mode", "coordinates"}, {"x", x}, {"y", y}}, point};
}

Json Desktop::type_text(const std::string& snapshot_id, const std::string& text) {
    const auto wide = utf16(text);
    auto& s = *state_;
    s.validate(snapshot_id);
    s.require_window_snapshot();
    std::vector<INPUT> events;
    events.reserve(wide.size() * 2);
    for (const wchar_t unit : wide) {
        events.push_back(keyboard_input(0, unit, KEYEVENTF_UNICODE));
        events.push_back(keyboard_input(0, unit, KEYEVENTF_UNICODE | KEYEVENTF_KEYUP));
    }
    s.validate(snapshot_id);
    if (!s.focused_control || focus_in(s.window) != s.focused_control) {
        throw std::runtime_error("Focus the desired control and take a new snapshot.");
    }
    s.snapshot_id.clear();
    send_inputs(events.data(), static_cast<UINT>(events.size()));
    return {{"performed", true}, {"utf16_units", wide.size()}};
}

Json Desktop::press_key(const std::string& snapshot_id, const std::string& key) {
    auto& s = *state_;
    if (key == "Win") {
        s.validate(snapshot_id);
        if (!s.desktop_scope) throw std::runtime_error("Use snapshot_desktop before pressing Win.");
        if (s.window != GetForegroundWindow()) {
            throw std::runtime_error("The active window changed. Take a new desktop snapshot before pressing Win.");
        }
        INPUT events[]{keyboard_input(VK_LWIN, 0, 0), keyboard_input(VK_LWIN, 0, KEYEVENTF_KEYUP)};
        s.snapshot_id.clear();
        send_inputs(events, 2);
        return {{"performed", true}, {"key", key}};
    }
    static const std::unordered_map<std::string, WORD> keys = {
        {"Enter", VK_RETURN}, {"Tab", VK_TAB}, {"Escape", VK_ESCAPE}, {"Backspace", VK_BACK},
        {"Delete", VK_DELETE}, {"Left", VK_LEFT}, {"Right", VK_RIGHT}, {"Up", VK_UP}, {"Down", VK_DOWN}
    };
    const auto found = keys.find(key);
    const bool control = key == "Ctrl+S" || key == "Ctrl+W";
    if (!control && found == keys.end()) throw std::runtime_error("Unsupported key.");
    s.validate(snapshot_id);
    s.require_window_snapshot();
    if (!s.focused_control || focus_in(s.window) != s.focused_control) {
        throw std::runtime_error("Focus the desired control and take a new snapshot.");
    }
    s.snapshot_id.clear();
    if (control) {
        const WORD vk = key == "Ctrl+S" ? 'S' : 'W';
        INPUT events[]{keyboard_input(VK_CONTROL, 0, 0), keyboard_input(vk, 0, 0),
                       keyboard_input(vk, 0, KEYEVENTF_KEYUP),
                       keyboard_input(VK_CONTROL, 0, KEYEVENTF_KEYUP)};
        send_inputs(events, 4);
    } else {
        const WORD vk = found->second;
        const DWORD flags = vk == VK_DELETE || (vk >= VK_LEFT && vk <= VK_DOWN) ? KEYEVENTF_EXTENDEDKEY : 0;
        INPUT events[]{keyboard_input(vk, 0, flags), keyboard_input(vk, 0, flags | KEYEVENTF_KEYUP)};
        send_inputs(events, 2);
    }
    return {{"performed", true}, {"key", key}};
}
