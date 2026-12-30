# Only the application builds request a bundle by default. A remote CLI is
# always built with OFF, so the Linux executables never contain one another.
set(MAIOR_SSH_BUNDLE "" CACHE STRING "Bundle Linux SSH executables (AUTO for desktop, OFF for CLI, REQUIRED for release)")
set_property(CACHE MAIOR_SSH_BUNDLE PROPERTY STRINGS "" AUTO REQUIRED OFF)
if(MAIOR_SSH_BUNDLE STREQUAL "")
  set(MAIOR_SSH_BUNDLE OFF)
  if(MAIOR_WINDOWS_DESKTOP OR MAIOR_LINUX_DESKTOP)
    set(MAIOR_SSH_BUNDLE AUTO)
  endif()
endif()
set(MAIOR_SSH_LINUX_DIR "" CACHE PATH "Use a previously built linux-hosts directory")
set(MAIOR_SSH_TOOLCHAIN_DIR "" CACHE PATH "Optional directory of Linux cross compilers")
set(MAIOR_SSH_WSL "AUTO" CACHE STRING "Windows: installed Ubuntu distribution for local builds, AUTO or OFF")
if(NOT MAIOR_SSH_BUNDLE MATCHES "^(AUTO|REQUIRED|OFF)$")
  message(FATAL_ERROR "MAIOR_SSH_BUNDLE must be AUTO, REQUIRED or OFF")
endif()

target_sources(maior_ssh PRIVATE ssh/bundle.cpp)
if(MAIOR_SSH_BUNDLE STREQUAL "OFF")
  return()
endif()
find_package(Python3 3.9 QUIET COMPONENTS Interpreter)
if(NOT Python3_Interpreter_FOUND OR NOT MAIOR_WEB)
  if(MAIOR_SSH_BUNDLE STREQUAL "REQUIRED")
    message(FATAL_ERROR "Bundled SSH requires Python 3.9+ and the web interface")
  endif()
  message(WARNING "SSH disabled. Building the Linux helpers requires Python 3.9+ and the web interface.")
  return()
endif()

set(host_output "${CMAKE_BINARY_DIR}/linux-hosts")
# Recheck the toolchain and payloads on every build, including when a helper
# has disappeared. Nested Ninja builds and the generated include are incremental.
add_custom_target(maior-linux-hosts
  COMMAND "${Python3_EXECUTABLE}" -IB "${PROJECT_SOURCE_DIR}/scripts/linux-hosts.py"
          "--out=${host_output}" "--web=${web_dist}" "--version=${MAIOR_VERSION}"
          "--mode=${MAIOR_SSH_BUNDLE}" "--prebuilt=${MAIOR_SSH_LINUX_DIR}"
          "--toolchain=${MAIOR_SSH_TOOLCHAIN_DIR}" "--wsl=${MAIOR_SSH_WSL}"
  BYPRODUCTS "${host_output}/linux_images.inc"
  DEPENDS ${web_built}
  COMMENT "Checking Linux SSH helpers for ${MAIOR_VERSION}"
  VERBATIM
)
add_dependencies(maior_ssh maior-linux-hosts)
target_include_directories(maior_ssh PRIVATE "${host_output}")
target_compile_definitions(maior_ssh PRIVATE MAIOR_SSH_BUNDLE=1)
