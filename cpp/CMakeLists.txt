cmake_minimum_required(VERSION 3.20)
project(chess_overlay_cpp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT WIN32)
    message(FATAL_ERROR "chess_overlay is Windows-only (Windows.Graphics.Capture, Direct2D, Win32).")
endif()

# ---- Dear ImGui (settings window), pinned to the v1.93.1 release commit --------------------
include(FetchContent)
FetchContent_Declare(imgui
    URL https://github.com/ocornut/imgui/archive/1ddd7ee13d12cf2663ca175141e38398fab39711.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(imgui)

add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp
)
target_include_directories(imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_compile_definitions(imgui PUBLIC UNICODE _UNICODE)
target_link_libraries(imgui PUBLIC d3d11 d3dcompiler dxgi dwmapi)

# ---- application --------------------------------------------------------------------------
add_executable(chess_overlay
    src/main.cpp
    src/capture.cpp
    src/overlay.cpp
    src/settings_window.cpp
    src/chess.cpp
    src/uci_engine.cpp
    src/vision.cpp
    src/game_record.cpp
    src/app_settings.cpp
)

target_compile_definitions(chess_overlay PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)

if(MSVC)
    target_compile_options(chess_overlay PRIVATE /W4 /permissive- /EHsc /utf-8)
endif()

target_link_libraries(chess_overlay PRIVATE
    imgui d3d11 dxgi d2d1 dwrite dwmapi windowsapp user32 gdi32
)
# GUI program: no console window. Keep wmain() as entry point.
set_target_properties(chess_overlay PROPERTIES WIN32_EXECUTABLE TRUE)
if(MSVC)
    target_link_options(chess_overlay PRIVATE /ENTRY:wmainCRTStartup)
endif()
target_link_libraries(chess_overlay PRIVATE comdlg32 shell32)

# Put stockfish.exe (from the project folder, if present) next to the built exe, so the automatic
# engine search finds it however the project is built (VS Code, Visual Studio, build.cmd).
set(CHESS_OVERLAY_STOCKFISH "${CMAKE_CURRENT_SOURCE_DIR}/../stockfish.exe")
if(EXISTS "${CHESS_OVERLAY_STOCKFISH}")
    add_custom_command(TARGET chess_overlay POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CHESS_OVERLAY_STOCKFISH}" "$<TARGET_FILE_DIR:chess_overlay>"
        COMMENT "Copying stockfish.exe next to chess_overlay.exe")
endif()
