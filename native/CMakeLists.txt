cmake_minimum_required(VERSION 3.20)
project(dsscc_native C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_library(dsscc_core STATIC
  src/fs_walk.c
  src/goomba.c
  src/matching.c
  src/bmp.c
  src/json.c
  src/hash.c
  src/rom_matching.c
  src/image_ops.c
  src/providers.c
  src/local_pack.c
  src/sd_scan.c
)
target_include_directories(dsscc_core PUBLIC include PRIVATE src)
if(MSVC)
  # Sources and tests contain UTF-8 literals; read them as UTF-8, not ANSI.
  target_compile_options(dsscc_core PRIVATE /utf-8)
endif()

find_package(Threads REQUIRED)
target_link_libraries(dsscc_core PUBLIC Threads::Threads)
if(UNIX)
  target_link_libraries(dsscc_core PRIVATE m)
endif()

option(DSSCC_BUILD_TESTS "Build native core tests" ON)
if(DSSCC_BUILD_TESTS)
  enable_testing()
  add_executable(dsscc_core_test tests/test_core.c)
  target_link_libraries(dsscc_core_test PRIVATE dsscc_core)
  add_test(NAME core COMMAND dsscc_core_test)
  add_executable(dsscc_engine_test tests/test_engine.c)
  target_link_libraries(dsscc_engine_test PRIVATE dsscc_core)
  add_test(NAME engine COMMAND dsscc_engine_test)
  if(MSVC)
    target_compile_options(dsscc_core_test PRIVATE /utf-8)
    target_compile_options(dsscc_engine_test PRIVATE /utf-8)
  endif()
endif()

if(WIN32)
  add_executable(dsscc_win32 WIN32
    win32/main.c
    win32/http_winhttp.c
    win32/image_wic.c
    win32/app.rc
  )
  target_compile_definitions(dsscc_win32 PRIVATE UNICODE _UNICODE)
  if(MINGW)
    target_link_options(dsscc_win32 PRIVATE -municode)
  endif()
  target_link_libraries(dsscc_win32 PRIVATE dsscc_core winhttp ole32 windowscodecs comctl32 gdi32 user32 shell32 dwmapi uxtheme)
  target_include_directories(dsscc_win32 PRIVATE include src)
endif()
