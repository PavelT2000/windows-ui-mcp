#include "desktop.h"
#include "mcp_tools.h"
#include "demo_session.h"
#include "file_ops.h"
#include "activity_overlay.h"
#include "notepad_demo.h"

#include <algorithm>
#include <charconv>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <system_error>

#include <fcntl.h>
#include <io.h>

namespace {

Json reply(const Json& id, Json result) {
    return {{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}};
}

Json error(const Json& id, int code, const std::string& message) {
    Json response = {{"jsonrpc", "2.0"}, {"error", {{"code", code}, {"message", message}}}};
    if (!id.is_null()) response["id"] = id;
    return response;
}

Json tool_result(Json data, const std::string& image = {}, bool failed = false) {
    Json content = Json::array({{{"type", "text"}, {"text", data.dump()}}});
    if (!image.empty()) {
        content.push_back({{"type", "image"}, {"mimeType", "image/png"}, {"data", image}});
    }
    return {{"content", std::move(content)}, {"structuredContent", std::move(data)}, {"isError", failed}};
}

const std::string& string_arg(const Json& args, const char* key) {
    const auto it = args.find(key);
    if (it == args.end() || !it->is_string()) {
        throw std::runtime_error(std::string(key) + " must be a string.");
    }
    return it->get_ref<const std::string&>();
}

int pixel_arg(const Json& args, const char* key) {
    const auto it = args.find(key);
    if (it != args.end() && it->is_number_integer()) {
        const auto value = it->get<std::uint64_t>();
        if (value <= static_cast<std::uint64_t>(std::numeric_limits<int>::max())) {
            return static_cast<int>(value);
        }
    }
    throw std::runtime_error(std::string(key) + " must be a nonnegative pixel coordinate.");
}

void require_properties(const Json& args, std::initializer_list<std::string_view> allowed) {
    for (auto it = args.begin(); it != args.end(); ++it) {
        if (std::find(allowed.begin(), allowed.end(), it.key()) == allowed.end()) {
            throw std::runtime_error("Unexpected argument: " + it.key());
        }
    }
}

class Server {
public:
    Server(DWORD target_pid, bool notepad_demo, bool window_demo)
        : desktop_(target_pid),
          desktop_access_(target_pid == 0 && !notepad_demo && !window_demo),
          tools_(available_tools(window_demo, notepad_demo, desktop_access_)) {
        if (notepad_demo) demo_ = std::make_unique<NotepadDemo>();
        if (window_demo) window_demo_ = std::make_unique<DemoSession>();
    }

    Json handle(const Json& request) {
        if (!request.is_object() || request.value("jsonrpc", Json{}) != "2.0" ||
            !request.contains("method") || !request["method"].is_string()) {
            return error(nullptr, -32600, "Invalid JSON-RPC request.");
        }

        const auto method = request["method"].get<std::string>();
        if (!request.contains("id")) {
            if (method == "notifications/initialized" && initializing_) active_ = true;
            return nullptr;
        }
        const auto& id = request["id"];
        if (!id.is_number_integer() && !id.is_string()) {
            return error(nullptr, -32600, "Invalid request ID.");
        }
        const Json params = request.value("params", Json::object());
        if (!params.is_object()) return error(id, -32602, "params must be an object.");

        if (method == "ping") return reply(id, Json::object());
        if (method == "initialize") {
            if (initializing_) return error(id, -32600, "Already initialized.");
            if (!params.contains("protocolVersion") || !params["protocolVersion"].is_string() ||
                !params.contains("capabilities") || !params["capabilities"].is_object() ||
                !params.contains("clientInfo") || !params["clientInfo"].is_object()) {
                return error(id, -32602, "initialize requires protocolVersion, capabilities, and clientInfo.");
            }
            const auto requested = params["protocolVersion"].get<std::string>();
            const auto version = requested == "2025-06-18" ? requested : "2025-11-25";
            initializing_ = true;
            return reply(id, {
                {"protocolVersion", version},
                {"serverInfo", {{"name", "windows-ui-mcp"}, {"version", "0.1.0"}}},
                {"capabilities", {{"tools", Json::object()}}},
                {"instructions", desktop_access_
                    ? "Use the GUI for interactive work. Observe the active app with snapshot, or use snapshot_desktop and click to navigate between apps. Prefer UI Automation IDs inside an app and take a fresh snapshot after input. Prefer rename_file for a known file rename; it needs one call and no screenshot. Always call finish_session as your final tool call when you finish using the GUI so the on-screen activity border hides immediately."
                    : "Observe the foreground window before each action. Prefer UI Automation IDs; use PNG coordinates for custom controls."}
            });
        }
        if (!active_) return error(id, -32000, "MCP initialization is incomplete.");
        if (method == "tools/list") {
            return reply(id, {{"tools", tools_}});
        }
        if (method != "tools/call") return error(id, -32601, "Method not found.");
        if (!params.contains("name") || !params["name"].is_string()) {
            return error(id, -32602, "tools/call requires a tool name.");
        }

        const auto name = params["name"].get<std::string>();
        if (std::none_of(tools_.begin(), tools_.end(), [&name](const Json& tool) { return tool.at("name") == name; })) {
            return error(id, -32602, "Unknown tool.");
        }
        const Json args = params.value("arguments", Json::object());
        if (!args.is_object()) return error(id, -32602, "arguments must be an object.");
        if (name == "finish_session") {
            Json result;
            try {
                if (!args.empty()) throw std::runtime_error("finish_session takes no arguments.");
                activity_.hide();
                result = tool_result({{"finished", true}});
            } catch (const std::exception& e) {
                result = tool_result({{"message", e.what()}}, {}, true);
            }
            return reply(id, std::move(result));
        }
        const bool takes_snapshot = name == "snapshot" || name == "snapshot_desktop";
        ActivityOverlay::Call activity(activity_, takes_snapshot);
        Json result;
        try {
            result = call(name, args);
        } catch (const std::exception& e) {
            result = tool_result({{"message", e.what()}}, {}, true);
        }
        if (window_demo_) {
            try {
                window_demo_->record(name, args, result);
            } catch (const std::exception& e) {
                // Ошибка записи не должна скрывать уже выполненное действие и провоцировать повтор.
                std::cerr << e.what() << '\n';
            }
        }
        return reply(id, std::move(result));
    }

private:
    Json call(const std::string& name, const Json& args) {
        if (name == "rename_file") {
            require_properties(args, {"path", "new_name"});
            return tool_result({{"performed", true}, {"path", rename_file(string_arg(args, "path"),
                                                                          string_arg(args, "new_name"))}});
        }
        if (name == "snapshot_desktop") {
            require_properties(args, {"include_image", "monitor"});
            const int monitor = args.contains("monitor") ? pixel_arg(args, "monitor") : 0;
            if (monitor == 0 && args.contains("monitor")) throw std::runtime_error("monitor must be a positive ID.");
            auto observation = desktop_.observe_desktop(args.value("include_image", true), monitor);
            return tool_result(std::move(observation.data), observation.png_base64);
        }
        if (name == "open_demo_window") {
            if (!args.empty()) throw std::runtime_error("This demo tool takes no arguments.");
            return tool_result(window_demo_->open(desktop_));
        }
        if (name == "open_notepad_demo" || name == "rename_and_run_demo") {
            if (!args.empty()) throw std::runtime_error("This demo tool takes no arguments.");
            return tool_result(name == "open_notepad_demo" ? demo_->open(desktop_) : demo_->rename_and_run());
        }
        if (demo_) demo_->activate();
        if (window_demo_) window_demo_->activate();
        if (name == "snapshot") {
            require_properties(args, {"include_image"});
            auto observation = desktop_.observe(args.value("include_image", true));
            return tool_result(std::move(observation.data), observation.png_base64);
        }

        const auto& snapshot = string_arg(args, "snapshot_id");
        if (name == "click") {
            require_properties(args, {"snapshot_id", "element_id", "x", "y"});
            const bool by_element = args.contains("element_id");
            if (by_element && (args.contains("x") || args.contains("y"))) {
                throw std::runtime_error("Choose either element_id or pixel coordinates.");
            }
            const auto aim = [this](POINT point) { activity_.show_pointer(point); };
            auto click = by_element
                ? desktop_.click_element(snapshot, string_arg(args, "element_id"), aim)
                : desktop_.click_point(snapshot, pixel_arg(args, "x"), pixel_arg(args, "y"), aim);
            return tool_result(std::move(click.data));
        }
        if (name == "type_text") {
            require_properties(args, {"snapshot_id", "text"});
            return tool_result(desktop_.type_text(snapshot, string_arg(args, "text")));
        }
        require_properties(args, {"snapshot_id", "key"});
        const auto& key = string_arg(args, "key");
        if (demo_ && key == "Ctrl+W") demo_->validate_saved();
        auto result = desktop_.press_key(snapshot, key);
        if (demo_ && key == "Ctrl+W") demo_->mark_closed();
        return tool_result(std::move(result));
    }

    Desktop desktop_;
    const bool desktop_access_;
    const Json tools_;
    ActivityOverlay activity_;
    std::unique_ptr<NotepadDemo> demo_;
    std::unique_ptr<DemoSession> window_demo_;
    bool initializing_ = false;
    bool active_ = false;
};

DWORD target_pid(int argc, char** argv) {
    if (argc == 1) return 0;
    if (argc == 3 && std::string_view(argv[1]) == "--target-pid") {
        const std::string_view arg(argv[2]);
        DWORD pid = 0;
        const auto parsed = std::from_chars(arg.data(), arg.data() + arg.size(), pid);
        if (parsed.ec == std::errc{} && parsed.ptr == arg.data() + arg.size() && pid != 0) {
            return pid;
        }
    }
    throw std::runtime_error("Usage: windows-ui-mcp.exe [--target-pid PID | --demo | --notepad-demo]");
}

}  // namespace

int main(int argc, char** argv) {
    try {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        _setmode(_fileno(stdin), _O_BINARY);
        _setmode(_fileno(stdout), _O_BINARY);
        const bool notepad = argc == 2 && std::string_view(argv[1]) == "--notepad-demo";
        const bool demo = argc == 2 && std::string_view(argv[1]) == "--demo";
        Server server(demo || notepad ? 0 : target_pid(argc, argv), notepad, demo);
        for (std::string line; std::getline(std::cin, line);) {
            const auto request = Json::parse(line, nullptr, false);
            const auto response = request.is_discarded()
                ? error(nullptr, -32700, "Invalid JSON.")
                : server.handle(request);
            if (!response.is_null()) std::cout << response.dump() << '\n' << std::flush;
        }
        return std::cin.bad() || std::cout.bad() ? 1 : 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
