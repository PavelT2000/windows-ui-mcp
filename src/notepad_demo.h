#pragma once

#include "desktop.h"

#include <filesystem>

class NotepadDemo {
public:
    Json open(Desktop& desktop);
    void activate() const;
    void validate_saved() const;
    void mark_closed() { close_sent_ = true; }
    Json rename_and_run();

private:
    bool document_visible() const;

    std::filesystem::path file_;
    HWND window_ = nullptr;
    DWORD pid_ = 0;
    bool close_sent_ = false;
    bool finished_ = false;
};
