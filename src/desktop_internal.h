#pragma once

#include "desktop.h"
#include "display_layout.h"
#include "win_com.h"

#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <uiautomation.h>

namespace desktop_detail {

struct CloseHandleDeleter {
    void operator()(HANDLE ptr) const { CloseHandle(ptr); }
};

SIZE image_dimensions(const RECT& rect);
std::string capture_png(const RECT& rect, SIZE image);
DWORD process_of(HWND window);
HWND focus_in(HWND window);
ComPtr<IUIAutomationInvokePattern> invoke_pattern(IUIAutomationElement* element);

}  // namespace desktop_detail

struct Desktop::State {
    void bind(DWORD pid);
    HWND foreground() const;
    void validate(std::string_view id) const;
    void require_window_snapshot() const;
    void walk(IUIAutomationElement* parent, IUIAutomationTreeWalker* walker, int depth, Json& output);

    desktop_detail::Apartment apartment;
    desktop_detail::ComPtr<IUIAutomation> automation = desktop_detail::create_com<IUIAutomation>(__uuidof(CUIAutomation));
    DWORD target_pid = 0;
    std::unique_ptr<void, desktop_detail::CloseHandleDeleter> target_process;
    std::string snapshot_id;
    std::uint64_t sequence = 0;
    HWND window = nullptr;
    HWND focused_control = nullptr;
    DWORD window_pid = 0;
    RECT screen{};
    RECT frame{};
    SIZE image{};
    bool desktop_scope = false;
    bool single_monitor = false;
    int visits = 0;
    std::unordered_map<std::string, desktop_detail::ComPtr<IUIAutomationElement>> invokable;
};
