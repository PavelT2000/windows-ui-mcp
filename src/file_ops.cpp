#include "file_ops.h"

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <memory>
#include <new>
#include <stdexcept>
#include <string_view>

namespace {

struct CloseFile {
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};

[[noreturn]] void file_error(const char* action) {
    const auto error = GetLastError();
    throw std::runtime_error(std::string(action) + " failed (Windows error " + std::to_string(error) + ").");
}

bool valid_name(const std::wstring& name) {
    return !name.empty() && name.size() <= 255 &&
           name.find_first_of(L"<>:\"/\\|?*") == std::wstring::npos &&
           name.back() != L'.' && name.back() != L' ' &&
           std::none_of(name.begin(), name.end(), [](wchar_t c) { return c < 32; });
}

bool reserved_name(const std::wstring& name) {
    auto base = name.substr(0, name.find(L'.'));
    while (!base.empty() && base.back() == L' ') base.pop_back();
    for (const wchar_t* device : {L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$"}) {
        if (CompareStringOrdinal(base.c_str(), -1, device, -1, TRUE) == CSTR_EQUAL) return true;
    }
    if (base.size() != 4 || std::wstring_view(L"123456789¹²³").find(base.back()) == std::wstring_view::npos) {
        return false;
    }
    return CompareStringOrdinal(base.data(), 3, L"COM", 3, TRUE) == CSTR_EQUAL ||
           CompareStringOrdinal(base.data(), 3, L"LPT", 3, TRUE) == CSTR_EQUAL;
}

std::filesystem::path utf8_path(const std::string& value) {
#if defined(__cpp_char8_t)
    return std::filesystem::path(std::u8string(value.begin(), value.end()));
#else
    return std::filesystem::u8path(value);
#endif
}

}  // namespace

std::string rename_file(const std::string& path, const std::string& new_name) {
    const auto source = utf8_path(path).make_preferred();
    const auto name = utf8_path(new_name).native();
    if (!source.is_absolute() || !source.has_filename() || path.find('\0') != std::string::npos ||
        source.native().rfind(L"\\\\.\\", 0) == 0 ||
        source.relative_path().native().find(L':') != std::wstring::npos) {
        throw std::runtime_error("path must be an absolute file path.");
    }
    if (!valid_name(name) || reserved_name(name)) {
        throw std::runtime_error("new_name must be a single valid Windows file name.");
    }
    const auto destination = source.parent_path() / name;
    // Сохраняем UTF-8 представление результата до изменения файла.
    const auto utf8 = destination.u8string();
    std::string result_path(reinterpret_cast<const char*>(utf8.data()), utf8.size());

    const HANDLE raw = CreateFileW(source.c_str(), DELETE | FILE_READ_ATTRIBUTES,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING,
                                   FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (raw == INVALID_HANDLE_VALUE) file_error("Open source file");
    const std::unique_ptr<void, CloseFile> file(raw);
    BY_HANDLE_FILE_INFORMATION current{};
    if (!GetFileInformationByHandle(file.get(), &current)) file_error("Read source file attributes");
    if (current.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) {
        throw std::runtime_error("The source must be a regular file.");
    }

    const auto& target = destination.native();
    if (target.size() > 32767) throw std::runtime_error("The destination path is too long.");
    const auto name_bytes = target.size() * sizeof(wchar_t);
    const auto bytes = sizeof(FILE_RENAME_INFO) + name_bytes;
    auto buffer = std::make_unique<std::byte[]>(bytes);
    auto* request = new (buffer.get()) FILE_RENAME_INFO{};
    request->ReplaceIfExists = FALSE;
    request->FileNameLength = static_cast<DWORD>(name_bytes);
    std::memcpy(buffer.get() + offsetof(FILE_RENAME_INFO, FileName), target.c_str(), name_bytes + sizeof(wchar_t));
    if (!SetFileInformationByHandle(file.get(), FileRenameInfo, request, static_cast<DWORD>(bytes))) {
        file_error("Rename file");
    }
    return result_path;
}
