cmake_minimum_required(VERSION 3.24)
project(EngineInspector VERSION 0.4.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")   # no Visual C++ package to install

include(FetchContent)
FetchContent_Declare(imgui GIT_REPOSITORY https://github.com/ocornut/imgui GIT_TAG dbb5eeaadffb6a3ba6a60de1290312e5802dba5a)     # v1.91.8
FetchContent_Declare(minhook GIT_REPOSITORY https://github.com/TsudaKageyu/minhook GIT_TAG c3fcafdc10146beb5919319d0683e44e3c30d537) # v1.3.4
FetchContent_GetProperties(imgui)
FetchContent_GetProperties(minhook)
if(NOT imgui_POPULATED)
  FetchContent_Populate(imgui)
endif()
if(NOT minhook_POPULATED)
  FetchContent_Populate(minhook)
endif()

add_library(decoder STATIC ${minhook_SOURCE_DIR}/src/hde/hde64.c)
target_include_directories(decoder PUBLIC ${minhook_SOURCE_DIR}/src/hde)
if(NOT WIN32)
  target_include_directories(decoder PUBLIC tests/not_windows)
endif()

add_library(core STATIC src/core/ini_file.cpp src/core/setting_db.cpp src/core/ini_check.cpp src/core/function_db.cpp src/core/code_scan.cpp src/core/perf.cpp src/core/speed_test.cpp)
target_link_libraries(core PUBLIC decoder)

add_library(ui STATIC src/ui/inspector.cpp ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_draw.cpp
            ${imgui_SOURCE_DIR}/imgui_tables.cpp ${imgui_SOURCE_DIR}/imgui_widgets.cpp)
target_include_directories(ui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_link_libraries(ui PUBLIC core)

add_executable(inicheck src/cli/main.cpp)
add_executable(core_tests tests/core_tests.cpp)
add_executable(ui_preview tests/ui_preview.cpp)
target_link_libraries(inicheck PRIVATE core)
target_link_libraries(core_tests PRIVATE core)
target_link_libraries(ui_preview PRIVATE ui)
set(OURS core ui inicheck core_tests ui_preview)

if(WIN32)
  add_library(minhook STATIC ${minhook_SOURCE_DIR}/src/buffer.c ${minhook_SOURCE_DIR}/src/hook.c ${minhook_SOURCE_DIR}/src/trampoline.c)
  target_include_directories(minhook PUBLIC ${minhook_SOURCE_DIR}/include)
  target_link_libraries(minhook PRIVATE decoder)

  add_library(game STATIC src/plugin/log.cpp src/plugin/memory.cpp src/plugin/call_counter.cpp src/plugin/frame_timer.cpp src/plugin/fallout4.cpp
              src/plugin/overlay.cpp ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp)
  target_link_libraries(game PUBLIC ui minhook d3d11 dxgi d3dcompiler bcrypt dbghelp)

  add_library(EngineInspector SHARED src/plugin/plugin.cpp)
  target_link_libraries(EngineInspector PRIVATE game)

  target_compile_definitions(EngineInspector PRIVATE INSPECTOR_VERSION="${PROJECT_VERSION}")

  add_executable(windows_tests tests/windows_tests.cpp)
  add_executable(fake_game tests/fake_game.cpp)
  target_link_libraries(fake_game PRIVATE core d3d11 dxgi bcrypt)
  target_link_options(fake_game PRIVATE /INCREMENTAL:NO)
  target_link_libraries(windows_tests PRIVATE game)
  target_link_options(windows_tests PRIVATE /INCREMENTAL:NO)
  list(APPEND OURS game EngineInspector windows_tests fake_game)
endif()

foreach(target IN LISTS OURS)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /utf-8 /permissive-)
    target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra)
  endif()
endforeach()
