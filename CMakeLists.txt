cmake_minimum_required(VERSION 3.16)
project(vnhook VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# Static runtimes so the binaries run in a bare Wine prefix without VC++/MinGW DLLs.
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  add_compile_options(/utf-8 /W4 /permissive-)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX)
else()
  add_compile_options(-Wall -Wextra)
endif()
if(MINGW)
  add_link_options(-static -static-libgcc -static-libstdc++)
endif()

set(VNHOOK_X86_WIN32 OFF)
set(VNHOOK_X64_WIN32 OFF)
if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 4)
  set(VNHOOK_X86_WIN32 ON)
elseif(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
  set(VNHOOK_X64_WIN32 ON)
endif()

# --- portable code shared by every target -----------------------------------
add_library(vnhook_common STATIC
  src/common/config.cpp
  src/common/console.cpp
  src/common/json.cpp
  src/common/net.cpp
  src/common/rosetta_wow64.cpp
  src/common/sigscan.cpp
  src/common/utf.cpp)
if(WIN32)
  target_link_libraries(vnhook_common PUBLIC ws2_32)
endif()
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9.1)
  target_link_libraries(vnhook_common PUBLIC stdc++fs)
endif()
find_package(Threads REQUIRED)
target_link_libraries(vnhook_common PUBLIC Threads::Threads)

# --- client and translator: Windows, Wine, or native Linux/macOS --------------
add_executable(vnhook-client src/client/client.cpp)
target_link_libraries(vnhook-client PRIVATE vnhook_common)

add_library(vnhook_translate STATIC
  src/common/http.cpp
  src/translate/cache.cpp
  src/translate/libre.cpp
  src/translate/llm.cpp
  src/translate/postprocess.cpp
  src/translate/profile.cpp)
target_link_libraries(vnhook_translate PUBLIC vnhook_common)

# https:// for hosted APIs: WinHTTP on Windows (part of the OS), libcurl
# elsewhere (in the macOS SDK; libcurl4-openssl-dev or similar on Linux).
# Kept out of vnhook_common so the hook DLL never loads a TLS stack.
if(WIN32)
  target_sources(vnhook_translate PRIVATE src/common/https_winhttp.cpp)
  target_link_libraries(vnhook_translate PUBLIC winhttp)
else()
  find_package(CURL)
  if(CURL_FOUND)
    target_sources(vnhook_translate PRIVATE src/common/https_curl.cpp)
    target_link_libraries(vnhook_translate PUBLIC CURL::libcurl)
  else()
    message(WARNING "libcurl not found: vnhook-translate is built without https:// support "
                    "(install the libcurl development package to enable it)")
    target_sources(vnhook_translate PRIVATE src/common/https_unavailable.cpp)
  endif()
endif()

add_executable(vnhook-translate src/translate/translate_main.cpp)
target_link_libraries(vnhook-translate PRIVATE vnhook_translate)

# Profiles always track the source tree; the ini is only installed once so
# local edits (API key, model) survive rebuilds.
add_custom_command(TARGET vnhook-translate POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/profiles $<TARGET_FILE_DIR:vnhook-translate>/profiles
  COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/config/vnhook-translate.ini
          -DDST=$<TARGET_FILE_DIR:vnhook-translate>/vnhook-translate.ini -P ${CMAKE_SOURCE_DIR}/cmake/copy_if_missing.cmake
  VERBATIM)

# --- hook DLL + injector: Windows (runs under Wine as well) ------------------
# The 32-bit build hooks SiglusEngine, KiriKiri, Aokana and the PAL engine; the
# 64-bit build (a separate build tree) hooks Summer Pockets REFLECTION BLUE.
set(VNHOOK_HOOK_SHARED
  src/hook/dllmain.cpp
  src/hook/frame_limit.cpp
  src/hook/hook_main.cpp
  src/hook/log.cpp
  src/hook/overlay.cpp
  src/hook/overlay_dxgi.cpp
  src/hook/overlay_panel.cpp
  src/hook/server.cpp)

if(VNHOOK_X86_WIN32)
  set(VNHOOK_HOOK_CORE
    src/hook/callhook.cpp
    src/hook/platform_win32.cpp
    src/common/rosetta_wow64_win32.cpp)
  set(VNHOOK_ENGINES
    src/hook/aokana.cpp
    src/hook/aokana_text.cpp
    src/hook/kag_text.cpp
    src/hook/kirikiri.cpp
    src/hook/message.cpp
    src/hook/mono.cpp
    src/hook/overlay_d3d9.cpp
    src/hook/pal.cpp
    src/hook/pal_text.cpp
    src/hook/scn_text.cpp
    src/hook/siglus.cpp
    src/hook/tjs.cpp)
elseif(VNHOOK_X64_WIN32)
  message(STATUS "64-bit build: vnhook.dll hooks Summer Pockets REFLECTION BLUE. SiglusEngine, KiriKiri, Aokana "
                 "and PAL are 32-bit: configure another build tree with `-A Win32` (MSVC) or an i686 MinGW toolchain.")
  set(VNHOOK_HOOK_CORE
    src/hook/callhook_x64.cpp
    src/hook/platform_win32.cpp)
  set(VNHOOK_ENGINES
    src/hook/luca.cpp
    src/hook/luca_text.cpp)
endif()

if(VNHOOK_X86_WIN32 OR VNHOOK_X64_WIN32)
  add_library(vnhook SHARED ${VNHOOK_HOOK_CORE} ${VNHOOK_HOOK_SHARED} ${VNHOOK_ENGINES})
  set_target_properties(vnhook PROPERTIES PREFIX "" OUTPUT_NAME vnhook)
  target_link_libraries(vnhook PRIVATE vnhook_common gdi32 user32 winmm)
  add_custom_command(TARGET vnhook POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/config/vnhook.ini
            -DDST=$<TARGET_FILE_DIR:vnhook>/vnhook.ini -P ${CMAKE_SOURCE_DIR}/cmake/copy_if_missing.cmake
    VERBATIM)

  add_executable(vnhook-inject src/inject/inject_win32.cpp)
  target_link_libraries(vnhook-inject PRIVATE vnhook_common shell32)
  if(VNHOOK_X86_WIN32)
    # The Rosetta 2 fix for WoW64 under Wine (src/common/rosetta_wow64.h).
    target_sources(vnhook-inject PRIVATE src/common/rosetta_wow64_win32.cpp)
  endif()
endif()

if(VNHOOK_X86_WIN32)
  # Development tool: renders the overlay off-screen and saves a screenshot.
  add_executable(overlay-preview
    tools/overlay_preview.cpp
    src/hook/frame_limit.cpp
    src/hook/log.cpp
    src/hook/overlay.cpp
    src/hook/overlay_d3d9.cpp
    src/hook/overlay_panel.cpp
    src/hook/platform_win32.cpp)
  target_link_libraries(overlay-preview PRIVATE vnhook_common d3d9 gdi32 user32 winmm)
endif()

# --- game library (vnhook-launcher): Windows, macOS, Linux --------------------
# The library's logic (Steam's files, the launch plan, processes) has no
# dependencies and is always built, for the tests. The window is Dear ImGui:
# Win32 and Direct3D 11 on Windows, GLFW and OpenGL 3 elsewhere. CMake
# downloads Dear ImGui, stb_image and GLFW (pinned versions) when configuring;
# set FETCHCONTENT_SOURCE_DIR_IMGUI / _GLFW to use local copies instead.
set(VNHOOK_LAUNCHER_SYSTEM src/launcher/system_posix.cpp)
if(WIN32)
  set(VNHOOK_LAUNCHER_SYSTEM src/launcher/system_win32.cpp)
endif()
add_library(vnhook_launcher_core STATIC
  src/launcher/components.cpp
  src/launcher/discord.cpp
  src/launcher/fs.cpp
  src/launcher/gameinfo.cpp
  src/launcher/hook_log.cpp
  src/launcher/library.cpp
  src/launcher/plan.cpp
  src/launcher/presets.cpp
  src/launcher/steam.cpp
  ${VNHOOK_LAUNCHER_SYSTEM})
target_link_libraries(vnhook_launcher_core PUBLIC vnhook_common)
if(WIN32)
  target_link_libraries(vnhook_launcher_core PUBLIC ole32 shell32 uuid advapi32)
endif()

option(VNHOOK_BUILD_LAUNCHER "Build vnhook-launcher, the game library (downloads Dear ImGui, stb_image and GLFW)" ON)
set(VNHOOK_LAUNCHER_WINDOW "auto" CACHE STRING "vnhook-launcher's window: auto, win32 (Direct3D 11) or glfw (OpenGL 3)")
if(VNHOOK_BUILD_LAUNCHER)
  include(FetchContent)
  if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)  # extracted files get the time of extraction
  endif()
  FetchContent_Declare(imgui
    URL https://github.com/ocornut/imgui/archive/refs/tags/v1.93.1.tar.gz
    URL_HASH SHA256=ab054563b427b32d3096a1bd975813d355aaabecfeb537f13cfda9d1dedfe2af)
  FetchContent_MakeAvailable(imgui)

  set(VNHOOK_STB_DIR ${CMAKE_BINARY_DIR}/_deps/stb)
  if(NOT EXISTS ${VNHOOK_STB_DIR}/stb_image.h)
    file(DOWNLOAD https://raw.githubusercontent.com/nothings/stb/6b5799bae8a1fe3792691ef4b72ae26434c3e799/stb_image.h
         ${VNHOOK_STB_DIR}/stb_image.h
         EXPECTED_HASH SHA256=dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020
         STATUS stb_status)
    list(GET stb_status 0 stb_code)
    if(NOT stb_code EQUAL 0)
      message(FATAL_ERROR "Could not download stb_image.h: ${stb_status}")
    endif()
  endif()

  set(VNHOOK_WINDOW ${VNHOOK_LAUNCHER_WINDOW})
  if(VNHOOK_WINDOW STREQUAL "auto")
    set(VNHOOK_WINDOW glfw)
    if(WIN32)
      set(VNHOOK_WINDOW win32)
    endif()
  endif()

  set(VNHOOK_IMGUI_SOURCES
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp)
  if(VNHOOK_WINDOW STREQUAL "win32")
    list(APPEND VNHOOK_IMGUI_SOURCES
      ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
      ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp)
  else()
    set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(glfw
      URL https://github.com/glfw/glfw/releases/download/3.4/glfw-3.4.zip
      URL_HASH SHA256=b5ec004b2712fd08e8861dc271428f048775200a2df719ccf575143ba749a3e9)
    FetchContent_MakeAvailable(glfw)
    find_package(OpenGL REQUIRED)
    list(APPEND VNHOOK_IMGUI_SOURCES
      ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
      ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp)
  endif()
  add_library(vnhook_imgui STATIC ${VNHOOK_IMGUI_SOURCES})
  target_include_directories(vnhook_imgui PUBLIC ${imgui_SOURCE_DIR})
  if(VNHOOK_WINDOW STREQUAL "win32")
    target_link_libraries(vnhook_imgui PUBLIC d3d11 d3dcompiler dxgi dwmapi)
  else()
    target_link_libraries(vnhook_imgui PUBLIC glfw OpenGL::GL)
  endif()

  add_executable(vnhook-launcher
    src/launcher/app.cpp
    src/launcher/images.cpp
    src/launcher/py_install.cpp
    src/launcher/session.cpp
    src/launcher/widgets.cpp)
  target_compile_definitions(vnhook-launcher PRIVATE
    VNHOOK_VERSION="${PROJECT_VERSION}"
    VNHOOK_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    VNHOOK_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    VNHOOK_VERSION_PATCH=${PROJECT_VERSION_PATCH})
  if(VNHOOK_WINDOW STREQUAL "win32")
    enable_language(RC)
    target_sources(vnhook-launcher PRIVATE src/launcher/main_win32.cpp src/launcher/vnhook-launcher.rc)
    set_target_properties(vnhook-launcher PROPERTIES WIN32_EXECUTABLE ON)
    if(MINGW)
      # The entry point is wWinMain, which MinGW only links with -municode.
      target_link_options(vnhook-launcher PRIVATE -municode)
    endif()
  else()
    target_sources(vnhook-launcher PRIVATE src/launcher/main_glfw.cpp)
    if(WIN32)
      target_link_libraries(vnhook-launcher PRIVATE user32)
    endif()
  endif()
  target_include_directories(vnhook-launcher PRIVATE ${VNHOOK_STB_DIR})
  target_link_libraries(vnhook-launcher PRIVATE vnhook_launcher_core vnhook_translate vnhook_imgui)
endif()

# --- tests -------------------------------------------------------------------
option(VNHOOK_BUILD_TESTS "Build unit tests" ON)
if(VNHOOK_BUILD_TESTS)
  enable_testing()
  set(VNHOOK_TEST_SOURCES
    tests/test_main.cpp
    tests/test_common.cpp
    tests/test_translate.cpp
    tests/test_overlay.cpp
    tests/test_message.cpp
    tests/test_kag_text.cpp
    tests/test_aokana_text.cpp
    tests/test_scn_text.cpp
    tests/test_luca_text.cpp
    tests/test_pal_text.cpp
    tests/test_launcher.cpp
    tests/test_rosetta_wow64.cpp
    src/launcher/session.cpp
    src/hook/aokana_text.cpp
    src/hook/frame_limit.cpp
    src/hook/kag_text.cpp
    src/hook/luca_text.cpp
    src/hook/message.cpp
    src/hook/overlay.cpp
    src/hook/pal_text.cpp
    src/hook/scn_text.cpp)
  if(VNHOOK_X86_WIN32)
    list(APPEND VNHOOK_TEST_SOURCES tests/test_callhook.cpp ${VNHOOK_HOOK_CORE})
  elseif(VNHOOK_X64_WIN32)
    list(APPEND VNHOOK_TEST_SOURCES tests/test_callhook_x64.cpp ${VNHOOK_HOOK_CORE})
  endif()
  add_executable(vnhook-tests ${VNHOOK_TEST_SOURCES})
  target_link_libraries(vnhook-tests PRIVATE vnhook_translate vnhook_launcher_core)
  add_test(NAME vnhook-tests COMMAND vnhook-tests)
endif()

# --- install: the layout vnhook-launcher looks for (src/launcher/components.h) --
# tools/package-windows.ps1 installs the 64-bit tree, then the 32-bit tree's
# hook component, into one folder.
if(VNHOOK_X86_WIN32 OR VNHOOK_X64_WIN32)
  if(VNHOOK_X86_WIN32)
    set(VNHOOK_HOOK_DEST x86)
  else()
    set(VNHOOK_HOOK_DEST x64)
  endif()
  install(FILES $<TARGET_FILE:vnhook> config/vnhook.ini DESTINATION ${VNHOOK_HOOK_DEST} COMPONENT hook)
  install(PROGRAMS $<TARGET_FILE:vnhook-inject> DESTINATION ${VNHOOK_HOOK_DEST} COMPONENT hook)
endif()
install(PROGRAMS $<TARGET_FILE:vnhook-translate> $<TARGET_FILE:vnhook-client> DESTINATION . COMPONENT tools)
install(FILES config/vnhook-translate.ini DESTINATION . COMPONENT tools)
install(DIRECTORY profiles/ DESTINATION profiles COMPONENT tools)
if(VNHOOK_BUILD_LAUNCHER)
  install(PROGRAMS $<TARGET_FILE:vnhook-launcher> DESTINATION . COMPONENT launcher)
endif()
# vnlearn's sources; the launcher makes its Python environment and data on first use.
install(DIRECTORY learn/ DESTINATION learn COMPONENT learn
  REGEX "/learn/(\\.venv|data|tests)$" EXCLUDE
  PATTERN "__pycache__" EXCLUDE
  PATTERN ".pytest_cache" EXCLUDE)
install(FILES LICENSE DESTINATION . COMPONENT docs)
install(FILES config/package-readme.txt DESTINATION . RENAME README.txt COMPONENT docs)
if(VNHOOK_BUILD_LAUNCHER)
  install(FILES ${imgui_SOURCE_DIR}/LICENSE.txt DESTINATION licenses RENAME dear-imgui.txt COMPONENT docs)
  if(NOT VNHOOK_WINDOW STREQUAL "win32")
    install(FILES ${glfw_SOURCE_DIR}/LICENSE.md DESTINATION licenses RENAME glfw.txt COMPONENT docs)
  endif()
endif()
