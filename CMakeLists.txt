cmake_minimum_required(VERSION 3.20)
project(cs2_internal CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---- vendored dependencies (libs/) ----
add_subdirectory(libs/minhook)

# ---- ImGui as a static lib ----
set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/libs/imgui)

add_library(imgui_dx11 STATIC
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_win32.cpp
    ${IMGUI_DIR}/backends/imgui_impl_dx11.cpp
)
target_include_directories(imgui_dx11 PUBLIC
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
)
target_compile_definitions(imgui_dx11 PUBLIC
    IMGUI_IMPL_WIN32_NO_PRAGMA_COMMENT  # don't auto-link winmm
)
target_link_libraries(imgui_dx11 PUBLIC d3d11 dxgi)

# ---- main DLL ----
add_library(cs2_internal SHARED dllmain.cpp)

target_include_directories(cs2_internal PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
)

target_link_libraries(cs2_internal PRIVATE
    imgui_dx11
    minhook
    d3d11
    dxgi
)

# ---- release build: no debug console and no test harness (tests/README.md "Safety") ----
# Default OFF: a normal build keeps both (SDK_DEBUG_CONSOLE and SDK_TESTS default to 1 in
# debug/Log.hpp / tests/Tests.hpp). ON compiles out the console, the profiler and the whole
# in-game test harness (F6/F7/F8, run.txt, the test hooks in features/*).
option(SDK_RELEASE "Release build: no debug console, no test harness" OFF)
if(SDK_RELEASE)
    target_compile_definitions(cs2_internal PRIVATE SDK_DEBUG_CONSOLE=0 SDK_TESTS=0)
endif()

# output as cs2_internal.dll
set_target_properties(cs2_internal PROPERTIES
    OUTPUT_NAME "cs2_internal"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

# ---- test helper: LoadLibrary injector used by tests/run.py (tests/README.md) ----
option(SDK_BUILD_TEST_INJECTOR "Build sdk_inject.exe for tests/run.py" ON)
if(SDK_BUILD_TEST_INJECTOR)
    add_executable(sdk_inject tests/inject.cpp)
    set_target_properties(sdk_inject PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
endif()
