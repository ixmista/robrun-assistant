cmake_minimum_required(VERSION 3.20)
project(RobRunAssistant VERSION 2.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)

if(MSVC)
    add_compile_options(/utf-8 /EHsc /bigobj /MP)
    add_compile_definitions(
        _CRT_SECURE_NO_WARNINGS
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        UNICODE
        _UNICODE
    )
    string(REGEX REPLACE "/W[0-4]" "" CMAKE_C_FLAGS "${CMAKE_C_FLAGS}")
    string(REGEX REPLACE "/W[0-4]" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
endif()

# ---- Vendor: SQLite3 ----
add_library(rr_sqlite STATIC
    vendor/sqlite/sqlite3.c
)
target_include_directories(rr_sqlite PUBLIC vendor/sqlite)
target_compile_definitions(rr_sqlite PRIVATE
    SQLITE_THREADSAFE=1
    SQLITE_ENABLE_FTS5
)
if(MSVC)
    target_compile_options(rr_sqlite PRIVATE /W0)
endif()

# ---- Vendor: Dear ImGui (Win32 + D3D11) ----
add_library(rr_imgui STATIC
    vendor/imgui/imgui.cpp
    vendor/imgui/imgui_draw.cpp
    vendor/imgui/imgui_tables.cpp
    vendor/imgui/imgui_widgets.cpp
    vendor/imgui/backends/imgui_impl_win32.cpp
    vendor/imgui/backends/imgui_impl_dx11.cpp
)
target_include_directories(rr_imgui PUBLIC
    vendor/imgui
    vendor/imgui/backends
)
target_link_libraries(rr_imgui PUBLIC
    d3d11
    dxgi
    d3dcompiler
    dwmapi
)
if(MSVC)
    target_compile_options(rr_imgui PRIVATE /W0)
endif()

# ---- Module: Data & SQLite & Calculators & MetaForge Sync ----
add_library(rr_data STATIC
    src/data/database.cpp
    src/data/i18n.cpp
    src/data/calculators.cpp
    src/data/api_sync.cpp
)
target_include_directories(rr_data PUBLIC
    src
    vendor
    vendor/nlohmann
)
target_link_libraries(rr_data PUBLIC
    rr_sqlite
    winhttp
)
if(MSVC)
    target_compile_options(rr_data PRIVATE /W3)
endif()

# ---- Module: External Vision & WinRT OCR Scanner ----
add_library(rr_vision STATIC
    src/vision/screen_capture.cpp
    src/vision/ocr_engine.cpp
    src/vision/inventory_scanner.cpp
    src/vision/loot_advisor.cpp
)
target_include_directories(rr_vision PUBLIC
    src
    vendor
    vendor/stb
)
target_link_libraries(rr_vision PUBLIC
    rr_data
    d3d11
    dxgi
    dwmapi
    ole32
    windowsapp
    runtimeobject
    gdi32
    user32
)
if(MSVC)
    target_compile_options(rr_vision PRIVATE /W3)
endif()

# ---- Module: Core Engine (LogWatcher, WindowHost, Audio, Recorder) ----
add_library(rr_core STATIC
    src/core/log_watcher.cpp
    src/core/window_host.cpp
    src/audio/sound_alert.cpp
    src/recorder/clip_recorder.cpp
)
target_include_directories(rr_core PUBLIC
    src
    vendor
    vendor/miniaudio
)
target_link_libraries(rr_core PUBLIC
    rr_data
    rr_imgui
    d3d11
    dxgi
    dwmapi
    ole32
    user32
    gdi32
    shell32
)
if(MSVC)
    target_compile_options(rr_core PRIVATE /W3)
endif()

# ---- Module: Studio UI, Tactical Map & HUD Overlay ----
add_library(rr_ui STATIC
    src/ui/theme.cpp
    src/ui/texture_cache.cpp
    src/ui/widgets.cpp
    src/ui/tactical_map.cpp
    src/ui/hud_overlay.cpp
    src/ui/app_ui.cpp
)
target_include_directories(rr_ui PUBLIC
    src
    src/ui
    vendor
    vendor/stb
)
target_link_libraries(rr_ui PUBLIC
    rr_data
    rr_imgui
    d3d11
    shell32
)
if(MSVC)
    target_compile_options(rr_ui PRIVATE /W3)
endif()

# ---- Main Portable Executable: RobRunAssistant ----
add_executable(RobRunAssistant WIN32
    src/main.cpp
)
target_include_directories(RobRunAssistant PRIVATE
    src
    vendor
)
target_link_libraries(RobRunAssistant PRIVATE
    rr_core
    rr_ui
    rr_vision
    rr_data
    rr_imgui
    d3d11
    dxgi
    dwmapi
    winhttp
    ole32
    windowsapp
    runtimeobject
    shell32
)
if(MSVC)
    target_compile_options(RobRunAssistant PRIVATE /W3)
    target_link_options(RobRunAssistant PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
endif()

# Copy assets/ and data/ next to RobRunAssistant.exe for 100% portable standalone package
add_custom_command(TARGET RobRunAssistant POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:RobRunAssistant>/assets"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:RobRunAssistant>/data"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/assets"
        "$<TARGET_FILE_DIR:RobRunAssistant>/assets"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/data"
        "$<TARGET_FILE_DIR:RobRunAssistant>/data"
    COMMENT "Packaging portable assets/ and data/ alongside RobRunAssistant.exe"
)

# ---- Unit Test Targets ----
enable_testing()

add_executable(test_data
    tests/test_data.cpp
)
target_include_directories(test_data PRIVATE src vendor)
target_link_libraries(test_data PRIVATE rr_data)
add_test(NAME test_data COMMAND test_data)

add_executable(test_log_parser
    tests/test_log_parser.cpp
)
target_include_directories(test_log_parser PRIVATE src vendor)
target_link_libraries(test_log_parser PRIVATE rr_core rr_data)
add_test(NAME test_log_parser COMMAND test_log_parser)

add_executable(test_vision
    tests/test_vision.cpp
)
target_include_directories(test_vision PRIVATE src vendor)
target_link_libraries(test_vision PRIVATE rr_vision rr_data)
add_test(NAME test_vision COMMAND test_vision)
