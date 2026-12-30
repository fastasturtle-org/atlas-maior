cmake_minimum_required(VERSION 3.28)
project(maior VERSION 0.1.0 LANGUAGES CXX)

if(NOT APPLE AND NOT WIN32 AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  message(FATAL_ERROR "Atlas Maior builds on macOS, Linux and Windows only")
endif()
if(WIN32 AND NOT MSVC)
  message(FATAL_ERROR "Atlas Maior builds on Windows with MSVC only")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(MAIOR_BUILD_TESTS "Build the tests" ON)
option(MAIOR_WEB "Build the web UI with pnpm and embed it in maior" ON)
option(MAIOR_WINDOWS_DESKTOP "Build the x64 Windows window alongside the CLI" OFF)
option(MAIOR_LINUX_DESKTOP "Build the GTK launcher alongside the Linux CLI" OFF)
set(MAIOR_WEB_DIST "" CACHE PATH "Embed this built web UI (a web/dist folder); no Node.js needed")
option(MAIOR_STATIC_RUNTIME "Link libstdc++ and libgcc statically (Linux)" OFF)
option(MAIOR_STATIC "Link every program fully statically, the C library too (Linux release binaries)" OFF)
set(MAIOR_VERSION "${PROJECT_VERSION}" CACHE STRING
    "The version that maior --version prints; a release build sets it from the tag")

# maior ssh compares the --version text of both sides, so the text must be the same on both.
if(NOT MAIOR_VERSION MATCHES "^[0-9A-Za-z][0-9A-Za-z.+_-]*$")
  message(FATAL_ERROR "MAIOR_VERSION must be letters, digits and . + _ -: '${MAIOR_VERSION}'")
endif()

if(MAIOR_WEB_DIST)
  if(NOT EXISTS "${MAIOR_WEB_DIST}/index.html")
    message(FATAL_ERROR "MAIOR_WEB_DIST has no index.html: ${MAIOR_WEB_DIST}")
  endif()
  set(MAIOR_WEB ON)
elseif(MAIOR_WEB)
  find_program(MAIOR_NODE node)
  # npm on Windows puts a shell script "pnpm" next to pnpm.cmd; only the .cmd runs there.
  find_program(MAIOR_PNPM NAMES pnpm.cmd pnpm.exe pnpm)
  set(missing "")
  foreach(tool IN ITEMS node pnpm)
    string(TOUPPER "MAIOR_${tool}" var)
    if(NOT ${var})
      list(APPEND missing ${tool})
    endif()
  endforeach()
  if(missing)
    list(JOIN missing ", " missing)
    message(FATAL_ERROR
      "The web UI is built with Node.js and pnpm. Not found: ${missing}. "
      "Install them (for example: brew install node pnpm), "
      "or configure with -DMAIOR_WEB=OFF to build maior without the web UI.")
  endif()
endif()

if(MAIOR_STATIC_RUNTIME AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_link_options(-static-libstdc++ -static-libgcc)
endif()

# Static glibc: getpwuid_r still loads the NSS modules of the host at run time. maior calls it
# only when $HOME is not set, and on Linux not for a delete; so the binary runs on any host.
if(MAIOR_STATIC)
  if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "MAIOR_STATIC is for Linux only")
  endif()
  add_link_options(-static)
endif()

if(MAIOR_LINUX_DESKTOP AND (NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT MAIOR_WEB))
  message(FATAL_ERROR "The Linux launcher needs a Linux build and the embedded map.")
endif()

# Windows: UTF-8 source and narrow strings, the wide (W) system API, no min and max macros.
if(MAIOR_WINDOWS_DESKTOP)
  if(NOT MSVC OR NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64" OR NOT MAIOR_WEB)
    message(FATAL_ERROR "The desktop requires a Windows x64 MSVC build with the embedded map.")
  endif()
  enable_language(RC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
if(MSVC)
  add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/utf-8;/permissive-;/Zc:__cplusplus;/EHsc>")
  # getenv and the like are fine: their results are copied at once.
  add_compile_definitions(UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
endif()

# Windows: every program gets a manifest with UTF-8 as its code page, so a std::string path, the
# arguments and the environment are UTF-8 as on the other systems. It also gets the start code of
# src/scan/windows_start.cpp: a crash or a failed check never waits in a dialog box.
function(maior_program target)
  if(WIN32)
    target_sources(${target} PRIVATE "${PROJECT_SOURCE_DIR}/cmake/utf8.manifest"
                                     "${PROJECT_SOURCE_DIR}/src/scan/windows_start.cpp")
  endif()
endfunction()

add_library(maior_warnings INTERFACE)
if(MSVC)
  # C4324: a struct padded to its alignas, which is the point of the alignas.
  target_compile_options(maior_warnings INTERFACE "$<$<COMPILE_LANGUAGE:CXX>:/W4;/WX;/wd4324>")
else()
  target_compile_options(maior_warnings INTERFACE -Wall -Wextra -Wpedantic -Werror)
endif()
# GCC warns about members left out of a designated initializer; the code relies on their defaults.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  target_compile_options(maior_warnings INTERFACE -Wno-missing-field-initializers)
endif()

add_subdirectory(src)

if(MAIOR_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
