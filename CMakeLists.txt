cmake_minimum_required(VERSION 3.24)
project(windows_ui_mcp LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "This project requires Windows.")
endif()

include(FetchContent)
set(JSON_BuildTests OFF CACHE INTERNAL "")
set(json_url https://codeload.github.com/nlohmann/json/tar.gz/refs/tags/v3.12.0)
set(json_hash 4b92eb0c06d10683f7447ce9406cb97cd4b453be18d7279320f7b2f025c10187)

# System curl uses the Windows trust store, including with MinGW CMake builds.
set(system_curl "$ENV{SystemRoot}/System32/curl.exe")
if(EXISTS "${system_curl}" AND NOT FETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON)
    set(json_archive "${CMAKE_BINARY_DIR}/nlohmann-json-v3.12.0.tar.gz")
    if(NOT EXISTS "${json_archive}")
        execute_process(
            COMMAND "${system_curl}" --fail --silent --show-error --location
                --connect-timeout 15 --max-time 90
                --output "${json_archive}.download" "${json_url}"
            COMMAND_ERROR_IS_FATAL ANY
        )
        file(SHA256 "${json_archive}.download" downloaded_hash)
        if(NOT downloaded_hash STREQUAL json_hash)
            message(FATAL_ERROR "nlohmann/json archive checksum mismatch")
        endif()
        file(RENAME "${json_archive}.download" "${json_archive}")
    endif()
    set(json_url "${json_archive}")
endif()

FetchContent_Declare(nlohmann_json
    URL "${json_url}"
    URL_HASH SHA256=${json_hash}
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE
)
FetchContent_MakeAvailable(nlohmann_json)

add_executable(windows-ui-mcp
    src/main.cpp
    src/mcp_tools.cpp
    src/desktop.cpp
    src/desktop_capture.cpp
    src/desktop_input.cpp
    src/display_layout.cpp
    src/activity_overlay.cpp
    src/file_ops.cpp
    src/notepad_demo.cpp
    src/demo_window.cpp
    src/demo_session.cpp
)
target_link_libraries(windows-ui-mcp PRIVATE nlohmann_json::nlohmann_json
    user32 gdi32 msimg32 dwmapi ole32 oleaut32 uiautomationcore windowscodecs crypt32 uuid
)

add_executable(mcp-demo WIN32 src/demo.cpp)
target_link_libraries(mcp-demo PRIVATE user32 gdi32)

foreach(target windows-ui-mcp mcp-demo)
    target_compile_features(${target} PRIVATE cxx_std_17)
    set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_definitions(${target} PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00
    )
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    if(MINGW)
        target_link_options(${target} PRIVATE -static)
    endif()
endforeach()

if(MINGW)
    target_link_options(mcp-demo PRIVATE -municode)
endif()
