cmake_minimum_required(VERSION 3.16)
project(vnhook LANGUAGES CXX)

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
if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 4)
  set(VNHOOK_X86_WIN32 ON)
endif()

# --- portable code shared by every target -----------------------------------
add_library(vnhook_common STATIC
  src/common/config.cpp
  src/common/console.cpp
  src/common/json.cpp
  src/common/net.cpp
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

# --- hook DLL + injector: 32-bit Windows (runs under Wine as well) -----------
set(VNHOOK_HOOK_CORE
  src/hook/callhook.cpp
  src/hook/platform_win32.cpp)

if(VNHOOK_X86_WIN32)
  add_library(vnhook SHARED
    ${VNHOOK_HOOK_CORE}
    src/hook/aokana.cpp
    src/hook/aokana_text.cpp
    src/hook/dllmain.cpp
    src/hook/frame_limit.cpp
    src/hook/hook_main.cpp
    src/hook/kag_text.cpp
    src/hook/kirikiri.cpp
    src/hook/log.cpp
    src/hook/message.cpp
    src/hook/mono.cpp
    src/hook/overlay.cpp
    src/hook/overlay_d3d9.cpp
    src/hook/overlay_dxgi.cpp
    src/hook/overlay_panel.cpp
    src/hook/scn_text.cpp
    src/hook/server.cpp
    src/hook/siglus.cpp
    src/hook/tjs.cpp)
  set_target_properties(vnhook PROPERTIES PREFIX "" OUTPUT_NAME vnhook)
  target_link_libraries(vnhook PRIVATE vnhook_common gdi32 user32 winmm)
  add_custom_command(TARGET vnhook POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/config/vnhook.ini
            -DDST=$<TARGET_FILE_DIR:vnhook>/vnhook.ini -P ${CMAKE_SOURCE_DIR}/cmake/copy_if_missing.cmake
    VERBATIM)

  add_executable(vnhook-inject src/inject/inject_win32.cpp)
  target_link_libraries(vnhook-inject PRIVATE vnhook_common shell32)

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
elseif(WIN32)
  message(WARNING "SiglusEngine and KiriKiri are 32-bit. Configure with `-A Win32` (MSVC) or an i686 MinGW "
                  "toolchain to build vnhook.dll and vnhook-inject; only the client and translator are built now.")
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
    src/hook/aokana_text.cpp
    src/hook/frame_limit.cpp
    src/hook/kag_text.cpp
    src/hook/message.cpp
    src/hook/overlay.cpp
    src/hook/scn_text.cpp)
  if(VNHOOK_X86_WIN32)
    list(APPEND VNHOOK_TEST_SOURCES tests/test_callhook.cpp ${VNHOOK_HOOK_CORE})
  endif()
  add_executable(vnhook-tests ${VNHOOK_TEST_SOURCES})
  target_link_libraries(vnhook-tests PRIVATE vnhook_translate)
  add_test(NAME vnhook-tests COMMAND vnhook-tests)
endif()
