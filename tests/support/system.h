#pragma once

#include <catch2/catch_test_macros.hpp>

// A test tagged [macos] or [linux] also skips itself on another system: only ctest filters by the
// tag, a test binary run by hand does not. A test that starts a server or the runner must not run
// where it was not meant to.
#if defined(__APPLE__)
#define MAIOR_ONLY_MACOS() (void)0
#else
#define MAIOR_ONLY_MACOS() SKIP("a macOS test")
#endif

#if defined(__linux__)
#define MAIOR_ONLY_LINUX() (void)0
#else
#define MAIOR_ONLY_LINUX() SKIP("a Linux test")
#endif
