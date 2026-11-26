#include "notepad_demo.h"
#include "demo_window.h"

#include <dwmapi.h>

#include <array>
#include <stdexcept>
#include <string_view>

namespace {

struct HandleDeleter {
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};
using Handle = std::unique_ptr<void, HandleDeleter>;

Handle open_file(const std::filesystem::path& path, DWORD access, DWORD sharing, DWORD disposition,
                 SECURITY_ATTRIBUTES* security = nullptr) {
    HANDLE handle = CreateFileW(path.c_str(), access, sharing, security, disposition,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) throw std::runtime_error("Unable to open the demo file.");
    return Handle(handle);
}

std::filesystem::path system_program(const wchar_t* name) {
    std::array<wchar_t, MAX_PATH> buffer{};
    const UINT size = GetSystemDirectoryW(buffer.data(), static_cast<UINT>(buffer.size()));
    if (size == 0 || size >= buffer.size()) throw std::runtime_error("Windows system directory unavailable.");
    return std::filesystem::path(buffer.data()) / name;
}

bool title_matches(HWND window, std::wstring_view filename) {
    std::array<wchar_t, 512> title{};
    const int length = GetWindowTextW(window, title.data(), static_cast<int>(title.size()));
    return length > 0 && std::wstring_view(title.data(), length).find(filename) != std::wstring_view::npos;
}

bool shell_hidden(HWND window) {
    DWORD cloaked = 0;
    return SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
           (cloaked & DWM_CLOAKED_SHELL) != 0;
}

bool is_notepad_process(DWORD pid) {
    const Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    std::array<wchar_t, 1024> path{};
    DWORD length = static_cast<DWORD>(path.size());
    return process && QueryFullProcessImageNameW(process.get(), 0, path.data(), &length) &&
           _wcsicmp(std::filesystem::path(path.data()).filename().c_str(), L"notepad.exe") == 0;
}

struct WindowSearch {
    std::wstring_view filename;
    HWND window = nullptr;
    DWORD pid = 0;
};

BOOL CALLBACK find_notepad(HWND candidate, LPARAM parameter) {
    auto& search = *reinterpret_cast<WindowSearch*>(parameter);
    DWORD pid = 0;
    if (!IsWindowVisible(candidate) || !title_matches(candidate, search.filename)) return TRUE;
    GetWindowThreadProcessId(candidate, &pid);
    if (!is_notepad_process(pid)) return TRUE;
    search.window = candidate;
    search.pid = pid;
    return FALSE;
}

void require_demo_script(HANDLE file) {
    std::array<char, 128> buffer{};
    DWORD count = 0;
    if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr)) {
        throw std::runtime_error("Unable to read the saved demo script.");
    }
    const std::string_view content(buffer.data(), count);
    if (content != "@echo off\r\necho MCP Notepad demo OK" &&
        content != "@echo off\r\necho MCP Notepad demo OK\r\n" &&
        content != "@echo off\necho MCP Notepad demo OK" &&
        content != "@echo off\necho MCP Notepad demo OK\n") {
        throw std::runtime_error("The saved file does not match the exact harmless demo script.");
    }
}

std::string path_utf8(const std::filesystem::path& path) {
    const auto value = path.generic_u8string();
    return {value.begin(), value.end()};
}

Json run_batch(const std::filesystem::path& file) {
    SECURITY_ATTRIBUTES inherit{};
    inherit.nLength = sizeof(inherit);
    inherit.bInheritHandle = TRUE;
    HANDLE pipe_read = nullptr;
    HANDLE pipe_write = nullptr;
    if (!CreatePipe(&pipe_read, &pipe_write, &inherit, 0)) throw std::runtime_error("CreatePipe failed.");
    const Handle read_end(pipe_read);
    Handle write_end(pipe_write);
    if (!SetHandleInformation(read_end.get(), HANDLE_FLAG_INHERIT, 0)) {
        throw std::runtime_error("Unable to configure the output pipe.");
    }
    const auto input = open_file(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 OPEN_EXISTING, &inherit);

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = input.get();
    startup.hStdOutput = write_end.get();
    startup.hStdError = write_end.get();
    PROCESS_INFORMATION process{};
    auto command = L"cmd.exe /d /s /c " + file.filename().wstring();
    const auto cmd = system_program(L"cmd.exe");
    if (!CreateProcessW(cmd.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                        nullptr, file.parent_path().c_str(), &startup, &process)) {
        throw std::runtime_error("Unable to run the validated demo batch.");
    }
    const Handle child(process.hProcess);
    const Handle thread(process.hThread);
    write_end.reset();
    if (WaitForSingleObject(child.get(), 5000) != WAIT_OBJECT_0) {
        TerminateProcess(child.get(), 1);
        throw std::runtime_error("The demo command did not finish.");
    }
    DWORD exit_code = 1;
    if (!GetExitCodeProcess(child.get(), &exit_code)) throw std::runtime_error("Exit status unavailable.");
    std::array<char, 128> buffer{};
    DWORD count = 0;
    if (!ReadFile(read_end.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr)) {
        throw std::runtime_error("Demo output unavailable.");
    }
    const std::string output(buffer.data(), count);
    if (exit_code != 0 || output != "MCP Notepad demo OK\r\n") {
        throw std::runtime_error("The demo batch did not produce its expected output.");
    }
    return {{"batch_path", path_utf8(file)}, {"exit_code", exit_code}, {"stdout", output}};
}

}  // namespace

Json NotepadDemo::open(Desktop& desktop) {
    if (!file_.empty()) throw std::runtime_error("This session already created a demo file.");
    std::array<wchar_t, 32768> module{};
    const DWORD size = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
    if (size == 0 || size >= module.size()) throw std::runtime_error("Unable to locate the server binary.");
    const std::wstring token = std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    const auto folder = std::filesystem::path(module.data()).parent_path() / (L"mcp-clean-" + token);
    if (!std::filesystem::create_directory(folder)) throw std::runtime_error("Demo directory already exists.");
    file_ = folder / (L"mcp-demo-" + token + L".txt");
    open_file(file_, GENERIC_WRITE, 0, CREATE_NEW);

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const auto notepad = system_program(L"notepad.exe");
    auto command = L"notepad.exe \"" + file_.wstring() + L"\"";
    if (!CreateProcessW(notepad.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        nullptr, &startup, &process)) {
        throw std::runtime_error("Unable to launch Notepad.");
    }
    const Handle child(process.hProcess);
    const Handle thread(process.hThread);

    const auto filename = file_.filename().wstring();
    WindowSearch search{filename};
    for (int attempt = 0; !search.window && attempt < 80; ++attempt) {
        EnumWindows(find_notepad, reinterpret_cast<LPARAM>(&search));
        if (!search.window) Sleep(100);
    }
    if (!search.window) throw std::runtime_error("Notepad did not open the demo document.");
    window_ = search.window;
    pid_ = search.pid;
    desktop.bind_target(pid_);
    activate();
    return {{"file_path", path_utf8(file_)}, {"notepad_pid", pid_}};
}

bool NotepadDemo::document_visible() const {
    DWORD process = 0;
    return window_ && GetWindowThreadProcessId(window_, &process) && process == pid_ &&
           title_matches(window_, file_.filename().wstring());
}

void NotepadDemo::activate() const {
    if (!window_ || finished_ || close_sent_) throw std::runtime_error("Open the demo document first.");
    for (int attempt = 0; attempt < 8; ++attempt) {
        if (document_visible()) {
            if (shell_hidden(window_)) {
                throw std::runtime_error("Notepad is on a different virtual desktop. Activate that desktop and retry.");
            }
            activate_demo_window(window_);
            if (GetForegroundWindow() == window_ && document_visible()) return;
        }
        Sleep(150);
    }
    throw std::runtime_error("The demo Notepad window could not be activated.");
}

void NotepadDemo::validate_saved() const {
    const auto file = open_file(file_, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING);
    require_demo_script(file.get());
}

Json NotepadDemo::rename_and_run() {
    if (finished_ || !close_sent_) throw std::runtime_error("Save and close the demo document first.");
    for (int attempt = 0; document_visible() && attempt < 30; ++attempt) Sleep(100);
    if (document_visible()) throw std::runtime_error("The demo document is still open.");
    validate_saved();
    auto batch = file_;
    batch.replace_extension(L".bat");
    if (!MoveFileW(file_.c_str(), batch.c_str())) throw std::runtime_error("Unable to rename TXT to BAT.");
    finished_ = true;
    const auto locked = open_file(batch, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING);
    require_demo_script(locked.get());
    return run_batch(batch);
}
