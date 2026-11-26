#include <windows.h>

#include <array>
#include <string>

namespace {

constexpr int edit_id = 101;
constexpr int apply_id = 102;
constexpr int status_id = 103;
constexpr int width = 620;
constexpr int height = 370;
constexpr auto title = L"MCP — тестовое окно";

struct Demo {
    HWND edit = nullptr;
    HWND apply = nullptr;
    HWND status = nullptr;
    RECT pad{};
    unsigned pad_clicks = 0;
};

int px(HWND window, int value) {
    return MulDiv(value, static_cast<int>(GetDpiForWindow(window)), 96);
}

void set_status(Demo& demo, const std::wstring& value) {
    SetWindowTextW(demo.status, value.c_str());
}

void layout(HWND window, Demo& demo) {
    RECT client{};
    GetClientRect(window, &client);
    const int margin = px(window, 24);
    const int button = px(window, 135);
    const int row = px(window, 96);
    const int row_height = px(window, 34);
    const int inner = client.right - margin * 2;
    MoveWindow(demo.edit, margin, row, inner - button - margin / 2, row_height, TRUE);
    MoveWindow(demo.apply, client.right - margin - button, row, button, row_height, TRUE);
    MoveWindow(demo.status, margin, px(window, 150), inner, px(window, 36), TRUE);
    demo.pad = {margin, px(window, 210), client.right - margin, client.bottom - margin};
    InvalidateRect(window, nullptr, TRUE);
}

void apply(Demo& demo) {
    std::array<wchar_t, 1025> value{};
    GetWindowTextW(demo.edit, value.data(), static_cast<int>(value.size()));
    set_status(demo, L"Применено: " + std::wstring(value.data()));
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* demo = reinterpret_cast<Demo*>(GetWindowLongPtrW(window, GWLP_USERDATA));

    switch (message) {
        case WM_CREATE: {
            const auto create_control = [window](DWORD ex, const wchar_t* cls, const wchar_t* text,
                                                 DWORD style, int id) {
                return CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style,
                    0, 0, 0, 0, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                    GetModuleHandleW(nullptr), nullptr);
            };
            demo->edit = create_control(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                        WS_TABSTOP | ES_AUTOHSCROLL, edit_id);
            demo->apply = create_control(0, L"BUTTON", L"Применить", WS_TABSTOP | BS_PUSHBUTTON, apply_id);
            demo->status = create_control(0, L"STATIC", L"Готово к проверке", SS_LEFT, status_id);
            if (!demo->edit || !demo->apply || !demo->status) return -1;
            for (HWND control : {demo->edit, demo->apply, demo->status}) {
                SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
            }
            SendMessageW(demo->edit, EM_SETLIMITTEXT, 1024, 0);
            layout(window, *demo);
            return 0;
        }
        case WM_SIZE:
            if (demo && demo->edit) layout(window, *demo);
            return 0;
        case WM_SETFOCUS:
            if (demo && demo->edit) SetFocus(demo->edit);
            return 0;
        case WM_DPICHANGED: {
            const auto& suggested = *reinterpret_cast<const RECT*>(lparam);
            SetWindowPos(window, nullptr, suggested.left, suggested.top,
                         suggested.right - suggested.left, suggested.bottom - suggested.top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wparam) == apply_id && HIWORD(wparam) == BN_CLICKED) apply(*demo);
            return 0;
        case WM_LBUTTONUP: {
            const POINT point{static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam))};
            if (PtInRect(&demo->pad, point)) {
                ++demo->pad_clicks;
                set_status(*demo, L"Кликов по полотну: " + std::to_wstring(demo->pad_clicks));
                InvalidateRect(window, &demo->pad, FALSE);
            }
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(window, &paint);
            SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
            SetBkMode(dc, TRANSPARENT);
            RECT heading{px(window, 24), px(window, 18), px(window, 596), px(window, 44)};
            DrawTextW(dc, L"Проверка управления Windows через MCP", -1, &heading, DT_SINGLELINE);
            RECT help{px(window, 24), px(window, 55), px(window, 596), px(window, 86)};
            DrawTextW(dc, L"Введите текст и нажмите «Применить». Ниже — область для клика по координатам.",
                      -1, &help, DT_SINGLELINE);
            // Полотно нарисовано в родительском окне. Отдельного HWND или элемента UIA у него нет.
            HBRUSH fill = CreateSolidBrush(demo->pad_clicks ? RGB(22, 113, 82) : RGB(17, 98, 143));
            FillRect(dc, &demo->pad, fill);
            DeleteObject(fill);
            SetTextColor(dc, RGB(255, 255, 255));
            DrawTextW(dc, L"Полотно для клика по координатам", -1, &demo->pad,
                      DT_SINGLELINE | DT_CENTER | DT_VCENTER);
            EndPaint(window, &paint);
            return 0;
        }
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW cls{};
    cls.lpfnWndProc = window_proc;
    cls.hInstance = instance;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    cls.lpszClassName = L"WindowsMcpDemo";
    if (!RegisterClassW(&cls)) return 1;

    Demo demo;
    constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    const UINT dpi = GetDpiForSystem();
    RECT bounds{0, 0, MulDiv(width, dpi, 96), MulDiv(height, dpi, 96)};
    AdjustWindowRectExForDpi(&bounds, style, FALSE, WS_EX_CONTROLPARENT, dpi);
    const int outer_width = bounds.right - bounds.left;
    const int outer_height = bounds.bottom - bounds.top;
    HWND window = CreateWindowExW(WS_EX_CONTROLPARENT, cls.lpszClassName, title, style,
        (GetSystemMetrics(SM_CXSCREEN) - outer_width) / 2,
        (GetSystemMetrics(SM_CYSCREEN) - outer_height) / 2,
        outer_width, outer_height, nullptr, nullptr, instance, &demo);
    if (!window) return 1;
    ShowWindow(window, SW_SHOWNORMAL);
    SetForegroundWindow(window);
    SetFocus(demo.edit);
    UpdateWindow(window);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    return static_cast<int>(message.wParam);
}
