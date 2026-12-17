cmake_minimum_required(VERSION 3.25)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")

project(farterm VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 99)

# --- libvterm (vendored, unmodified; see third_party/libvterm/VERSION.txt) ---
set(VTERM_DIR ${CMAKE_SOURCE_DIR}/third_party/libvterm)
add_library(vterm STATIC
    ${VTERM_DIR}/src/encoding.c
    ${VTERM_DIR}/src/keyboard.c
    ${VTERM_DIR}/src/mouse.c
    ${VTERM_DIR}/src/parser.c
    ${VTERM_DIR}/src/pen.c
    ${VTERM_DIR}/src/screen.c
    ${VTERM_DIR}/src/state.c
    ${VTERM_DIR}/src/unicode.c
    ${VTERM_DIR}/src/vterm.c
)
target_include_directories(vterm PUBLIC ${VTERM_DIR}/include)
target_compile_definitions(vterm PRIVATE _CRT_SECURE_NO_WARNINGS)
target_compile_options(vterm PRIVATE /W0 /utf-8)

# --- farterm ---
add_executable(farterm WIN32
    src/main.cpp
    src/window.cpp
    src/tabs.cpp
    src/input.cpp
    src/entry.cpp
    src/overlay.cpp
    src/config.cpp
    src/conpty.cpp
    src/image.cpp
    src/terminal.cpp
    src/renderer.cpp
    src/bar.cpp
    src/boxdraw.cpp
)
target_compile_definitions(farterm PRIVATE
    UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _HAS_EXCEPTIONS=0
)
target_compile_options(farterm PRIVATE /W4 /utf-8 /EHs-c- /GR-)
target_link_options(farterm PRIVATE /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF)
target_link_libraries(farterm PRIVATE vterm d2d1 dwrite windowscodecs ole32 uuid user32 gdi32 shell32 dwmapi)

set_target_properties(farterm PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/out"
)

# --- FarTermQView: Far Manager plugin that asks farterm to show pictures in the
# Quick View panel. Needs Far's plugin SDK header (plugin.hpp); skipped without it.
# Point FAR_SDK_DIR at the folder holding plugin.hpp if it is not found.
find_path(FAR_SDK_DIR plugin.hpp
    HINTS
        ENV FARSDK
        "E:/repos/far-local-build/out/Release.x64/PluginSDK/Headers.c"
        "E:/repos/FarManager/plugins/common/unicode"
    DOC "Folder containing Far Manager's plugin.hpp"
    NO_DEFAULT_PATH
)
if(FAR_SDK_DIR)
    add_library(FarTermQView SHARED
        plugin/farterm_qview.cpp
        plugin/farterm_qview.def
    )
    target_include_directories(FarTermQView SYSTEM PRIVATE ${FAR_SDK_DIR})
    target_compile_definitions(FarTermQView PRIVATE
        UNICODE _UNICODE NOMINMAX _HAS_EXCEPTIONS=0
    )
    target_compile_options(FarTermQView PRIVATE /W4 /utf-8 /EHs-c- /GR-)
    target_link_options(FarTermQView PRIVATE /OPT:REF /OPT:ICF)
    target_link_libraries(FarTermQView PRIVATE kernel32)
    set_target_properties(FarTermQView PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/out/FarTermQView"
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    )
else()
    message(STATUS "Far plugin SDK (plugin.hpp) not found - FarTermQView will not be built")
endif()
