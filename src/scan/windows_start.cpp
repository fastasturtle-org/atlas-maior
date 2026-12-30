// Built into every program on Windows (see maior_program in CMakeLists.txt), not into a library:
// a static object in a library would be left out when nothing refers to it.

#include <crtdbg.h>
#include <fcntl.h>
#include <io.h>
#include <windows.h>

#include <cstdio>
#include <cstdlib>

namespace {

// A crash, abort() or a failed check of the debug runtime ends the process with a message on
// stderr, never with a dialog box that waits for a click: tests and CI run with no one at the
// screen. Child processes inherit the error mode.
const bool kNoDialogs = [] {
  ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
  _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#if defined(_DEBUG)
  constexpr int kTypes[] = {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT};
  for (const int type : kTypes) {
    _CrtSetReportMode(type, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
  }
#endif
  return true;
}();

// Output is the same bytes as on the other systems: "\n" stays "\n", not "\r\n".
const bool kBinaryOutput = [] {
  (void)_setmode(_fileno(stdout), _O_BINARY);
  (void)_setmode(_fileno(stderr), _O_BINARY);
  return true;
}();

}  // namespace
