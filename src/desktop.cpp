#include "desktop_internal.h"

#include <algorithm>
#include <array>

namespace desktop_detail {

ComPtr<IUIAutomationInvokePattern> invoke_pattern(IUIAutomationElement* element) {
    IUIAutomationInvokePattern* raw = nullptr;
    element->GetCurrentPatternAs(UIA_InvokePatternId, __uuidof(IUIAutomationInvokePattern),
                                 reinterpret_cast<void**>(&raw));
    ComPtr<IUIAutomationInvokePattern> result;
    result.attach(raw);
    return result;
}

DWORD process_of(HWND window) {
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    return process;
}

HWND focus_in(HWND window) {
    GUITHREADINFO gui{};
    gui.cbSize = sizeof(gui);
    const auto thread = GetWindowThreadProcessId(window, nullptr);
    if (thread != 0 && GetGUIThreadInfo(thread, &gui) &&
        GetAncestor(gui.hwndFocus, GA_ROOT) == window) {
        return gui.hwndFocus;
    }
    return nullptr;
}

}  // namespace desktop_detail

using namespace desktop_detail;

namespace {

std::string utf8(std::wstring_view text) {
    if (text.empty()) return {};
    const auto length = static_cast<int>(text.size());
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
    if (bytes == 0) return {};
    std::string result(bytes, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), length, result.data(), bytes, nullptr, nullptr);
    return result;
}

RECT visible_client_area(HWND window, const RECT& screen) {
    RECT client{};
    if (!GetClientRect(window, &client)) throw std::runtime_error("Unable to read the window bounds.");
    POINT origin{};
    if (!ClientToScreen(window, &origin)) throw std::runtime_error("Unable to locate the window.");
    OffsetRect(&client, origin.x, origin.y);
    RECT visible{};
    if (!IntersectRect(&visible, &client, &screen)) {
        throw std::runtime_error("The foreground window is outside the desktop.");
    }
    return visible;
}

Json region(const RECT& rect) {
    return {{"x", rect.left}, {"y", rect.top}, {"width", rect.right - rect.left},
            {"height", rect.bottom - rect.top}};
}

const char* control_type(CONTROLTYPEID type) {
    switch (type) {
        case UIA_ButtonControlTypeId: return "button";
        case UIA_EditControlTypeId: return "edit";
        case UIA_TextControlTypeId: return "text";
        case UIA_CheckBoxControlTypeId: return "checkbox";
        case UIA_MenuItemControlTypeId: return "menu_item";
        case UIA_ListItemControlTypeId: return "list_item";
        case UIA_ComboBoxControlTypeId: return "combo_box";
        case UIA_PaneControlTypeId: return "pane";
        case UIA_HyperlinkControlTypeId: return "link";
        default: return "other";
    }
}

std::string element_name(IUIAutomationElement* element) {
    BSTR name = nullptr;
    if (FAILED(element->get_CurrentName(&name)) || !name) return {};
    const std::unique_ptr<wchar_t, decltype(&SysFreeString)> text(name, SysFreeString);
    return utf8(std::wstring_view(name, std::min<UINT>(SysStringLen(name), 512)));
}

}  // namespace

void Desktop::State::bind(DWORD pid) {
    std::unique_ptr<void, CloseHandleDeleter> process;
    if (pid != 0) {
        process.reset(OpenProcess(SYNCHRONIZE, FALSE, pid));
        if (!process) throw std::runtime_error("Unable to open the target process.");
    }
    target_pid = pid;
    target_process = std::move(process);
    snapshot_id.clear();
    invokable.clear();
}

HWND Desktop::State::foreground() const {
    if (target_process && WaitForSingleObject(target_process.get(), 0) != WAIT_TIMEOUT) {
        throw std::runtime_error("The target process is no longer running.");
    }
    HWND current = GetForegroundWindow();
    if (!current || IsIconic(current) || !IsWindowVisible(current)) {
        throw std::runtime_error("No visible foreground window.");
    }
    if (target_pid != 0 && process_of(current) != target_pid) {
        throw std::runtime_error("Activate the target window before using this tool.");
    }
    return current;
}

void Desktop::State::validate(std::string_view id) const {
    if (snapshot_id.empty() || id != snapshot_id) {
        throw std::runtime_error("Stale or unknown snapshot. Take a new snapshot.");
    }
    const RECT now_screen = virtual_screen();
    if (desktop_scope) {
        if (!EqualRect(&screen, &now_screen)) {
            throw std::runtime_error("The desktop geometry changed. Take a new desktop snapshot.");
        }
        if (single_monitor) {
            const HMONITOR monitor = MonitorFromRect(&frame, MONITOR_DEFAULTTONULL);
            MONITORINFO info{};
            info.cbSize = sizeof(info);
            if (!monitor || !GetMonitorInfoW(monitor, &info) || !EqualRect(&frame, &info.rcMonitor)) {
                throw std::runtime_error("The selected monitor changed. Take a new desktop snapshot.");
            }
        }
        return;
    }
    const HWND current = foreground();
    const RECT now_frame = visible_client_area(current, now_screen);
    if (current != window || process_of(current) != window_pid ||
        !EqualRect(&screen, &now_screen) || !EqualRect(&frame, &now_frame)) {
        throw std::runtime_error("The window or display geometry changed. Take a new snapshot.");
    }
}

void Desktop::State::require_window_snapshot() const {
    if (desktop_scope) throw std::runtime_error("Use snapshot to observe the active window before this action.");
}

void Desktop::State::walk(IUIAutomationElement* parent, IUIAutomationTreeWalker* walker, int depth, Json& output) {
    if (depth > 7 || visits >= 160) return;
    IUIAutomationElement* first = nullptr;
    if (FAILED(walker->GetFirstChildElement(parent, &first))) return;
    ComPtr<IUIAutomationElement> child;
    child.attach(first);
    while (child && visits++ < 160) {
        BOOL offscreen = TRUE;
        BOOL enabled = FALSE;
        BOOL focused = FALSE;
        CONTROLTYPEID type = 0;
        RECT rect{}, overlap{};
        child->get_CurrentIsOffscreen(&offscreen);
        child->get_CurrentIsEnabled(&enabled);
        child->get_CurrentHasKeyboardFocus(&focused);
        child->get_CurrentControlType(&type);
        if (!offscreen && SUCCEEDED(child->get_CurrentBoundingRectangle(&rect)) &&
            IntersectRect(&overlap, &rect, &frame)) {
            const std::string id = "e" + std::to_string(output.size() + 1);
            const bool can_invoke = static_cast<bool>(invoke_pattern(child.get()));
            output.push_back({{"id", id}, {"name", element_name(child.get())},
                              {"type", control_type(type)}, {"enabled", enabled != FALSE},
                              {"focused", focused != FALSE},
                              {"can_invoke", can_invoke}, {"bounds", region(rect)}});
            if (can_invoke) {
                child->AddRef();
                invokable[id].attach(child.get());
            }
        }
        walk(child.get(), walker, depth + 1, output);
        IUIAutomationElement* sibling = nullptr;
        if (visits >= 160 || FAILED(walker->GetNextSiblingElement(child.get(), &sibling))) break;
        child.attach(sibling);
    }
}


Desktop::Desktop(DWORD target_pid) : state_(std::make_unique<State>()) { bind_target(target_pid); }
Desktop::~Desktop() = default;

void Desktop::bind_target(DWORD target_pid) { state_->bind(target_pid); }

Observation Desktop::observe(bool include_image) {
    auto& s = *state_;
    s.snapshot_id.clear();
    s.invokable.clear();
    s.desktop_scope = false;
    s.window = s.foreground();
    s.focused_control = focus_in(s.window);
    s.window_pid = process_of(s.window);
    s.screen = virtual_screen();
    s.frame = visible_client_area(s.window, s.screen);
    s.image = include_image ? image_dimensions(s.frame) : SIZE{};
    s.visits = 0;

    Json elements = Json::array();
    IUIAutomationElement* raw_root = nullptr;
    ComPtr<IUIAutomationElement> root;
    const HRESULT root_status = s.automation->ElementFromHandle(s.window, &raw_root);
    root.attach(raw_root);
    IUIAutomationTreeWalker* raw_walker = nullptr;
    ComPtr<IUIAutomationTreeWalker> walker;
    const HRESULT walker_status = s.automation->get_ControlViewWalker(&raw_walker);
    walker.attach(raw_walker);
    const bool tree_available = SUCCEEDED(root_status) && SUCCEEDED(walker_status) && root && walker;
    if (tree_available) s.walk(root.get(), walker.get(), 0, elements);

    std::array<wchar_t, 512> title{};
    GetWindowTextW(s.window, title.data(), static_cast<int>(title.size()));
    const auto id = "s" + std::to_string(++s.sequence);
    Json data = {{"snapshot_id", id}, {"window_title", utf8(title.data())},
                 {"window_pid", s.window_pid}, {"frame", region(s.frame)},
                 {"image_included", include_image}, {"elements_available", tree_available},
                 {"element_limit_reached", s.visits >= 160}, {"elements", std::move(elements)}};
    if (include_image) data["image_size"] = {{"width", s.image.cx}, {"height", s.image.cy}};
    s.snapshot_id = id;
    try {
        s.validate(id);
        auto image = include_image ? capture_png(s.frame, s.image) : std::string{};
        s.validate(id);
        if (focus_in(s.window) != s.focused_control) {
            throw std::runtime_error("The keyboard focus changed during capture. Take a new snapshot.");
        }
        return {std::move(data), std::move(image)};
    } catch (...) {
        s.snapshot_id.clear();
        throw;
    }
}

Observation Desktop::observe_desktop(bool include_image, int monitor) {
    auto& s = *state_;
    if (s.target_pid != 0) throw std::runtime_error("Desktop snapshots are unavailable in a window-bound session.");
    s.snapshot_id.clear();
    s.invokable.clear();
    s.desktop_scope = true;
    s.single_monitor = monitor != 0;
    s.window = GetForegroundWindow();
    s.screen = virtual_screen();

    const auto monitors = collect_monitors();
    if (monitor < 0 || static_cast<std::size_t>(monitor) > monitors.size()) {
        throw std::runtime_error("Unknown monitor. Use snapshot_desktop with include_image false to list monitor IDs.");
    }
    s.frame = monitor == 0 ? s.screen : monitors.at(static_cast<std::size_t>(monitor - 1));
    s.image = include_image ? image_dimensions(s.frame) : SIZE{};
    Json displays = Json::array();
    for (const auto& bounds : monitors) {
        displays.push_back({{"monitor", displays.size() + 1}, {"frame", region(bounds)}});
    }

    const auto id = "s" + std::to_string(++s.sequence);
    s.snapshot_id = id;
    try {
        s.validate(id);
        auto image = include_image ? capture_png(s.frame, s.image) : std::string{};
        s.validate(id);
        Json data = {{"snapshot_id", id}, {"scope", "desktop"}, {"frame", region(s.frame)},
                     {"image_included", include_image}, {"monitors", std::move(displays)}};
        if (include_image) data["image_size"] = {{"width", s.image.cx}, {"height", s.image.cy}};
        return {std::move(data), std::move(image)};
    } catch (...) {
        s.snapshot_id.clear();
        throw;
    }
}
