#pragma once

#include <functional>
#include <memory>

#include <windows.h>
#include <nlohmann/json.hpp>

using Json = nlohmann::json;

struct Observation {
    Json data;
    std::string png_base64;
};

struct ClickResult {
    Json data;
    POINT screen_point;
};

class Desktop {
public:
    explicit Desktop(DWORD target_pid);
    ~Desktop();

    void bind_target(DWORD target_pid);
    Observation observe(bool include_image);
    Observation observe_desktop(bool include_image, int monitor);
    ClickResult click_element(const std::string& snapshot_id, const std::string& element_id,
                              const std::function<void(POINT)>& on_aim = {});
    ClickResult click_point(const std::string& snapshot_id, int x, int y,
                            const std::function<void(POINT)>& on_aim = {});
    Json type_text(const std::string& snapshot_id, const std::string& text);
    Json press_key(const std::string& snapshot_id, const std::string& key);

private:
    struct State;
    std::unique_ptr<State> state_;
};
