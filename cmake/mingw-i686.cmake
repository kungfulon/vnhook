# Cross-compile the 32-bit Windows binaries (hook DLL, injector) from Linux:
#   cmake -B build-win32 -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.cmake
#   cmake --build build-win32
# Debian/Ubuntu ship separate -posix and -win32 thread-model compilers; the
# posix one is needed for std::thread / std::mutex.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR i686)

set(_triple i686-w64-mingw32)
find_program(_cxx NAMES ${_triple}-g++-posix ${_triple}-g++ REQUIRED)
find_program(_cc NAMES ${_triple}-gcc-posix ${_triple}-gcc REQUIRED)
set(CMAKE_CXX_COMPILER ${_cxx})
set(CMAKE_C_COMPILER ${_cc})
# windres sits next to the compiler, which need not be on PATH.
get_filename_component(_bindir ${_cxx} DIRECTORY)
find_program(_rc NAMES ${_triple}-windres HINTS ${_bindir} REQUIRED)
set(CMAKE_RC_COMPILER ${_rc})

set(CMAKE_FIND_ROOT_PATH /usr/${_triple})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
