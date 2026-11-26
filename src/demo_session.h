#pragma once

#include "desktop.h"

#include <filesystem>

class DemoSession {
public:
    ~DemoSession();

    Json open(Desktop& desktop);
    void activate() const;
    void record(const std::string& tool, const Json& arguments, const Json& result);

private:
    HANDLE process_ = nullptr;
    HWND window_ = nullptr;
    DWORD pid_ = 0;
    std::filesystem::path evidence_;
};
