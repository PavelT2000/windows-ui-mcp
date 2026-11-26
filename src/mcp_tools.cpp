#include "mcp_tools.h"

namespace {

const Json tools = Json::parse(R"json([
  {
    "name": "snapshot",
    "description": "Observe the foreground window. Returns UI Automation elements and by default a PNG. Take a new snapshot after each action.",
    "inputSchema": {
      "type": "object", "additionalProperties": false,
      "properties": {"include_image": {"type": "boolean", "default": true}}
    },
    "annotations": {"readOnlyHint": true}
  },
  {
    "name": "click",
    "description": "Invoke a visible button by element ID, or click coordinates in the PNG from the same snapshot. Use image_size for x and y. The server converts from PNG pixels to the physical frame. Use exactly one addressing mode.",
    "inputSchema": {
      "type": "object", "additionalProperties": false,
      "properties": {
        "snapshot_id": {"type": "string"},
        "element_id": {"type": "string"},
        "x": {"type": "integer", "minimum": 0},
        "y": {"type": "integer", "minimum": 0}
      },
      "required": ["snapshot_id"],
      "oneOf": [
        {"required": ["element_id"], "not": {"anyOf": [{"required": ["x"]}, {"required": ["y"]}]}},
        {"required": ["x", "y"], "not": {"required": ["element_id"]}}
      ]
    },
    "annotations": {"readOnlyHint": false}
  },
  {
    "name": "type_text",
    "description": "Type Unicode into the focused control of the window from the latest snapshot.",
    "inputSchema": {
      "type": "object", "additionalProperties": false,
      "properties": {"snapshot_id": {"type": "string"}, "text": {"type": "string", "maxLength": 1024}},
      "required": ["snapshot_id", "text"]
    },
    "annotations": {"readOnlyHint": false}
  },
  {
    "name": "press_key",
    "description": "Press a named key in the window from the latest snapshot.",
    "inputSchema": {
      "type": "object", "additionalProperties": false,
      "properties": {
        "snapshot_id": {"type": "string"},
        "key": {"type": "string", "enum": ["Enter", "Tab", "Escape", "Backspace", "Delete", "Left", "Right", "Up", "Down", "Ctrl+S", "Ctrl+W"]}
      },
      "required": ["snapshot_id", "key"]
    },
    "annotations": {"readOnlyHint": false}
  }
])json");

const Json demo_tools = Json::parse(R"json([
  {
    "name": "open_notepad_demo",
    "description": "Create a new empty test document, open it in Windows Notepad, and activate it.",
    "inputSchema": {"type": "object", "additionalProperties": false}
  },
  {
    "name": "rename_and_run_demo",
    "description": "After saving and closing the test document, rename it to BAT and run the exact fixed echo demo. Returns captured output.",
    "inputSchema": {"type": "object", "additionalProperties": false}
  }
])json");

const Json open_demo_window_tool = Json::parse(R"json({
  "name": "open_demo_window",
  "description": "Launch the isolated Windows MCP training window for this session.",
  "inputSchema": {"type": "object", "additionalProperties": false},
  "annotations": {"readOnlyHint": false, "destructiveHint": false, "openWorldHint": false}
})json");

const Json desktop_tools = Json::parse(R"json([
  {
    "name": "snapshot_desktop",
    "description": "Observe the virtual desktop for GUI navigation across apps. Use image_size for click coordinates on the returned PNG. Omit monitor for the full desktop, or select a monitor ID returned in monitors. For a known file rename, use rename_file directly. Call finish_session when done.",
    "inputSchema": {
      "type": "object", "additionalProperties": false,
      "properties": {
        "include_image": {"type": "boolean", "default": true},
        "monitor": {"type": "integer", "minimum": 1}
      }
    },
    "annotations": {"readOnlyHint": true}
  },
  {
    "name": "rename_file",
    "description": "Rename a known file in its current folder without overwriting. Prefer this one call over Explorer or screenshots when the absolute source path and new file name are known. Use the GUI to discover the source path if needed.",
    "inputSchema": {
      "type": "object", "additionalProperties": false,
      "properties": {"path": {"type": "string"}, "new_name": {"type": "string"}},
      "required": ["path", "new_name"]
    },
    "annotations": {"readOnlyHint": false, "destructiveHint": true}
  },
  {
    "name": "finish_session",
    "description": "End the current GUI control session and immediately hide the on-screen activity border. Always call this as your final tool call after finishing the user's task.",
    "inputSchema": {"type": "object", "additionalProperties": false},
    "annotations": {"readOnlyHint": true}
  }
])json");

}  // namespace

Json available_tools(bool window_demo, bool notepad_demo, bool desktop_access) {
    Json result = tools;
    if (notepad_demo) result.insert(result.end(), demo_tools.begin(), demo_tools.end());
    if (window_demo) result.push_back(open_demo_window_tool);
    if (desktop_access) {
        for (auto& tool : result) {
            if (tool.at("name") == "press_key") {
                tool["description"] = "Press a named key in the active window. Use Win with snapshot_desktop to open or close Start.";
                tool["inputSchema"]["properties"]["key"]["enum"].push_back("Win");
            }
        }
        result.insert(result.end(), desktop_tools.begin(), desktop_tools.end());
    }
    return result;
}
