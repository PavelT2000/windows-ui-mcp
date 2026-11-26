#pragma once

#include <thread>
#include <windows.h>

class ActivityOverlay {
public:
    ActivityOverlay();
    ~ActivityOverlay();

    void show_pointer(POINT point) const;
    void hide() const;

    class Call {
    public:
        Call(const ActivityOverlay& overlay, bool captures_screen);
        ~Call();
        Call(const Call&) = delete;
        Call& operator=(const Call&) = delete;

    private:
        const ActivityOverlay& overlay_;
    };

private:
    void begin(bool captures_screen) const;
    void end() const;

    HWND controller_ = nullptr;
    std::thread thread_;
    mutable POINT last_pointer_{};
    mutable bool has_pointer_ = false;
};
