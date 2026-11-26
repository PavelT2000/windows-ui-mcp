#include "demo_session.h"
#include "demo_window.h"

#include <wincrypt.h>

#include <array>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace {

std::string utf8_path(const std::filesystem::path& path) {
    const auto value = path.generic_u8string();
    return {value.begin(), value.end()};
}

void save_png(const std::filesystem::path& path, const std::string& base64) {
    const DWORD length = static_cast<DWORD>(base64.size());
    DWORD bytes = 0;
    if (!CryptStringToBinaryA(base64.data(), length, CRYPT_STRING_BASE64, nullptr, &bytes, nullptr, nullptr)) {
        throw std::runtime_error("Unable to size the demo PNG.");
    }
    std::vector<BYTE> png(bytes);
    if (!CryptStringToBinaryA(base64.data(), length, CRYPT_STRING_BASE64, png.data(), &bytes, nullptr, nullptr)) {
        throw std::runtime_error("Unable to decode the demo PNG.");
    }
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(png.data()), bytes);
    if (!file) throw std::runtime_error("Unable to save the demo PNG.");
}

struct Search {
    DWORD pid;
    HWND window = nullptr;
};

BOOL CALLBACK find_demo(HWND window, LPARAM parameter) {
    auto& search = *reinterpret_cast<Search*>(parameter);
    DWORD pid = 0;
    if (!IsWindowVisible(window) || !GetWindowThreadProcessId(window, &pid) || pid != search.pid) {
        return TRUE;
    }
    wchar_t type[64]{};
    if (GetClassNameW(window, type, 64) && std::wstring_view(type) == L"WindowsMcpDemo") {
        search.window = window;
        return FALSE;
    }
    return TRUE;
}

}  // namespace

DemoSession::~DemoSession() {
    if (!process_) return;
    DWORD owner = 0;
    if (window_) GetWindowThreadProcessId(window_, &owner);
    if (owner == pid_) PostMessageW(window_, WM_CLOSE, 0, 0);
    if (WaitForSingleObject(process_, 1500) == WAIT_TIMEOUT) TerminateProcess(process_, 1);
    CloseHandle(process_);
}

Json DemoSession::open(Desktop& desktop) {
    if (process_) throw std::runtime_error("This session already opened a demo window.");
    std::array<wchar_t, 32768> module{};
    const auto length = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
    if (length == 0 || length >= module.size()) throw std::runtime_error("Unable to locate the server.");
    const auto directory = std::filesystem::path(module.data()).parent_path();
    const auto executable = directory / L"mcp-demo.exe";
    const auto path = directory / (L"demo-run-" + std::to_wstring(GetCurrentProcessId()) +
                                  L"-" + std::to_wstring(GetTickCount64()));
    if (!std::filesystem::create_directory(path)) throw std::runtime_error("Demo run already exists.");

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), nullptr, nullptr, nullptr, FALSE, 0, nullptr,
                        directory.c_str(), &startup, &process)) {
        throw std::runtime_error("Unable to launch mcp-demo.exe. Place it beside the server.");
    }
    CloseHandle(process.hThread);
    process_ = process.hProcess;
    pid_ = process.dwProcessId;
    evidence_ = path;
    Search search{pid_};
    for (int attempt = 0; !search.window && attempt < 40; ++attempt) {
        EnumWindows(find_demo, reinterpret_cast<LPARAM>(&search));
        if (!search.window) Sleep(100);
    }
    window_ = search.window;
    desktop.bind_target(pid_);
    activate();
    return {{"demo_pid", pid_}, {"evidence_directory", utf8_path(evidence_)}};
}

void DemoSession::activate() const {
    DWORD owner = 0;
    if (!window_ || WaitForSingleObject(process_, 0) != WAIT_TIMEOUT ||
        !GetWindowThreadProcessId(window_, &owner) || owner != pid_) {
        throw std::runtime_error("Call open_demo_window first.");
    }
    activate_demo_window(window_);
    if (GetForegroundWindow() != window_) throw std::runtime_error("The demo window could not be activated.");
}

void DemoSession::record(const std::string& tool, const Json& arguments, const Json& result) {
    if (evidence_.empty()) return;
    Json entry = {{"tool", tool}, {"arguments", arguments}, {"ok", !result.value("isError", false)},
                  {"result", result.value("structuredContent", Json::object())}};
    if (tool == "snapshot" && entry["ok"] == true) {
        const auto id = entry["result"]["snapshot_id"].get<std::string>();
        for (const auto& item : result["content"]) {
            if (item.value("type", std::string{}) != "image") continue;
            const auto name = id + ".png";
            save_png(evidence_ / name, item["data"].get_ref<const std::string&>());
            entry["image"] = name;
        }
    }
    std::ofstream log(evidence_ / "trace.jsonl", std::ios::binary | std::ios::app);
    log << entry.dump() << '\n';
    if (!log) throw std::runtime_error("Unable to write the demo trace.");
}
