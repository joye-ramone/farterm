cmake_minimum_required(VERSION 3.25)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")

project(farterm LANGUAGES C CXX RC)

# --- Version: what farterm.exe's Properties show. It comes from git - the
# newest v* tag, plus the number of commits since it - so a build of a tagged
# commit is that version and nothing has to be edited for a release. Without
# git (a source zip) it is the fallback below. -DFARTERM_VERSION=1.2.3 overrides.
# It is worked out when CMake configures, not on every build.
set(FARTERM_VERSION_FALLBACK "0.0.0") # unknown
if(NOT FARTERM_VERSION)
    find_package(Git QUIET)
    if(GIT_FOUND)
        execute_process(
            COMMAND ${GIT_EXECUTABLE} describe --tags --match "v[0-9]*" --dirty
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
            OUTPUT_VARIABLE FARTERM_VERSION
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
        )
    endif()
endif()
if(NOT FARTERM_VERSION MATCHES "^v?[0-9]+\\.[0-9]+")
    set(FARTERM_VERSION "${FARTERM_VERSION_FALLBACK}")
endif()
string(REGEX REPLACE "^v" "" FARTERM_VERSION_TEXT "${FARTERM_VERSION}")
string(REGEX MATCH "^([0-9]+)\\.([0-9]+)(\\.([0-9]+))?(-([0-9]+)-g[0-9a-f]+)?" _version_parts "${FARTERM_VERSION_TEXT}")
set(FARTERM_VERSION_MAJOR "${CMAKE_MATCH_1}")
set(FARTERM_VERSION_MINOR "${CMAKE_MATCH_2}")
set(FARTERM_VERSION_PATCH "${CMAKE_MATCH_4}")
set(FARTERM_VERSION_BUILD "${CMAKE_MATCH_6}") # commits since the tag
foreach(_part PATCH BUILD)
    if(FARTERM_VERSION_${_part} STREQUAL "")
        set(FARTERM_VERSION_${_part} 0)
    endif()
endforeach()
message(STATUS "farterm version: ${FARTERM_VERSION_TEXT}")
configure_file(src/version.h.in ${CMAKE_BINARY_DIR}/generated/version.h @ONLY)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 99)

# --- libvterm (vendored, with a few fixes; see third_party/libvterm/VERSION.txt) ---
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

# --- DDS files: DirectXTex's reader and converter (vendored, unmodified, only
# the files the reader needs; see third_party/DirectXTex/VERSION.txt) and bcdec,
# which decodes the block compressed formats (third_party/bcdec/VERSION.txt).
set(DXTEX_DIR ${CMAKE_SOURCE_DIR}/third_party/DirectXTex)
set(BCDEC_DIR ${CMAKE_SOURCE_DIR}/third_party/bcdec)
add_library(ddscodecs STATIC
    ${DXTEX_DIR}/DirectXTexDDS.cpp
    ${DXTEX_DIR}/DirectXTexImage.cpp
    ${DXTEX_DIR}/DirectXTexUtil.cpp
    ${DXTEX_DIR}/DirectXTexConvert.cpp
    src/bcdec_impl.cpp
    src/directxtex_parts.cpp
)
target_include_directories(ddscodecs SYSTEM PUBLIC ${DXTEX_DIR} ${BCDEC_DIR})
# bcdec: the exact BC4/BC5 decoder, which also knows the signed formats.
target_compile_definitions(ddscodecs PUBLIC BCDEC_BC4BC5_PRECISE)
target_compile_definitions(ddscodecs PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _HAS_EXCEPTIONS=0)
target_compile_options(ddscodecs PRIVATE /W0 /utf-8 /EHs-c- /GR-)

# --- SVG files: lunasvg and the plutovg it draws with (vendored, with a few
# changes; see third_party/lunasvg/VERSION.txt).
set(LUNASVG_DIR ${CMAKE_SOURCE_DIR}/third_party/lunasvg)
add_library(lunasvg STATIC
    ${LUNASVG_DIR}/source/graphics.cpp
    ${LUNASVG_DIR}/source/lunasvg.cpp
    ${LUNASVG_DIR}/source/svgelement.cpp
    ${LUNASVG_DIR}/source/svggeometryelement.cpp
    ${LUNASVG_DIR}/source/svglayoutstate.cpp
    ${LUNASVG_DIR}/source/svgpaintelement.cpp
    ${LUNASVG_DIR}/source/svgparser.cpp
    ${LUNASVG_DIR}/source/svgproperty.cpp
    ${LUNASVG_DIR}/source/svgrenderstate.cpp
    ${LUNASVG_DIR}/source/svgtextelement.cpp
    ${LUNASVG_DIR}/plutovg/source/plutovg-blend.c
    ${LUNASVG_DIR}/plutovg/source/plutovg-canvas.c
    ${LUNASVG_DIR}/plutovg/source/plutovg-font.c
    ${LUNASVG_DIR}/plutovg/source/plutovg-ft-math.c
    ${LUNASVG_DIR}/plutovg/source/plutovg-ft-raster.c
    ${LUNASVG_DIR}/plutovg/source/plutovg-ft-stroker.c
    ${LUNASVG_DIR}/plutovg/source/plutovg-matrix.c
    ${LUNASVG_DIR}/plutovg/source/plutovg-paint.c
    ${LUNASVG_DIR}/plutovg/source/plutovg-path.c
    ${LUNASVG_DIR}/plutovg/source/plutovg-rasterize.c
    ${LUNASVG_DIR}/plutovg/source/plutovg-surface.c
)
target_include_directories(lunasvg SYSTEM PUBLIC ${LUNASVG_DIR}/include ${LUNASVG_DIR}/plutovg/include)
target_compile_definitions(lunasvg PUBLIC LUNASVG_BUILD_STATIC PLUTOVG_BUILD_STATIC)
target_compile_definitions(lunasvg PRIVATE LUNASVG_BUILD PLUTOVG_BUILD NOMINMAX WIN32_LEAN_AND_MEAN
    _CRT_SECURE_NO_WARNINGS _HAS_EXCEPTIONS=0 STBI_MAX_DIMENSIONS=16384)
target_compile_options(lunasvg PRIVATE /W0 /utf-8 $<$<COMPILE_LANGUAGE:CXX>:/EHs-c-> $<$<COMPILE_LANGUAGE:CXX>:/GR->)

# --- farterm ---
add_executable(farterm WIN32
    src/main.cpp
    src/window.cpp
    src/tabs.cpp
    src/previews.cpp
    src/input.cpp
    src/entry.cpp
    src/overlay.cpp
    src/config.cpp
    src/conpty.cpp
    src/conwin.cpp
    src/environment.cpp
    src/image.cpp
    src/dds.cpp
    src/svg.cpp
    src/terminal.cpp
    src/renderer.cpp
    src/settings.cpp
    src/bar.cpp
    src/popup.cpp
    src/notice.cpp
    src/boxdraw.cpp
    src/updates.cpp
    third_party/ghupdate/update.cpp # vendored, unmodified; see its VERSION.txt
    src/farterm.rc
)
# The resource compiler looks for version.h and farterm.ico along these.
target_include_directories(farterm PRIVATE ${CMAKE_BINARY_DIR}/generated ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/third_party)
target_compile_definitions(farterm PRIVATE
    UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _HAS_EXCEPTIONS=0
)
target_compile_options(farterm PRIVATE /W4 /utf-8 /EHs-c- /GR-)
target_link_options(farterm PRIVATE /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF)
target_link_libraries(farterm PRIVATE vterm ddscodecs lunasvg d2d1 dwrite windowscodecs ole32 uuid user32 gdi32 shell32 dwmapi userenv advapi32)

set_target_properties(farterm PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/out"
)

# --- fbox.exe: starts farterm.exe --box and waits for it, for use in a shell.
add_executable(fbox src/fbox.cpp src/farterm.rc)
target_include_directories(fbox PRIVATE ${CMAKE_BINARY_DIR}/generated ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(fbox PRIVATE FBOX UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _HAS_EXCEPTIONS=0)
target_compile_options(fbox PRIVATE /W4 /utf-8 /EHs-c- /GR-)
target_link_options(fbox PRIVATE /SUBSYSTEM:CONSOLE /OPT:REF /OPT:ICF)
target_link_libraries(fbox PRIVATE user32)
set_target_properties(fbox PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/out")

# --- farterm_tests: the terminal state without a window or a child process.
# Run with `ctest --test-dir <build-dir>`, or the exe by itself.
option(FARTERM_BUILD_TESTS "Build the headless tests" ON)
if(FARTERM_BUILD_TESTS)
    enable_testing()
    add_executable(farterm_tests
        tests/unit/term_tests.cpp
        tests/unit/dds_tests.cpp
        tests/unit/svg_tests.cpp
        src/terminal.cpp
        src/dds.cpp
        src/svg.cpp
        src/environment.cpp
        src/config.cpp
    )
    target_include_directories(farterm_tests PRIVATE src)
    target_compile_definitions(farterm_tests PRIVATE
        UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _HAS_EXCEPTIONS=0
    )
    target_compile_options(farterm_tests PRIVATE /W4 /utf-8 /EHs-c- /GR-)
    target_link_libraries(farterm_tests PRIVATE vterm ddscodecs lunasvg windowscodecs ole32 uuid userenv advapi32)
    add_test(NAME terminal COMMAND farterm_tests)
endif()

# --- farterm.dll: the Far Manager plugin, farterm's side inside Far (pictures in
# the Quick View panel, history under the panels). Needs Far's plugin SDK header
# (plugin.hpp); skipped without it.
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
    add_library(farterm_plugin SHARED
        far/plugin/farterm_plugin.cpp
        far/plugin/farterm_plugin.def
        far/plugin/farterm_plugin.rc
    )
    target_include_directories(farterm_plugin SYSTEM PRIVATE ${FAR_SDK_DIR})
    target_include_directories(farterm_plugin PRIVATE ${CMAKE_BINARY_DIR}/generated) # version.h
    target_compile_definitions(farterm_plugin PRIVATE
        UNICODE _UNICODE NOMINMAX _HAS_EXCEPTIONS=0
    )
    target_compile_options(farterm_plugin PRIVATE /W4 /utf-8 /EHs-c- /GR-)
    target_link_options(farterm_plugin PRIVATE /OPT:REF /OPT:ICF)
    target_link_libraries(farterm_plugin PRIVATE kernel32)
    # The file is farterm.dll, in a folder of its own to copy into Far's Plugins.
    # Its import library and symbols keep the target's name: farterm.exe is built
    # in the same folders.
    set_target_properties(farterm_plugin PROPERTIES
        OUTPUT_NAME farterm
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/out/farterm"
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
        ARCHIVE_OUTPUT_NAME farterm_plugin
        PDB_NAME farterm_plugin
    )
else()
    message(STATUS "Far plugin SDK (plugin.hpp) not found - farterm.dll, the Far plugin, will not be built")
endif()
