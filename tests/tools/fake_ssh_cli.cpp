// Stand-in for a Windows SSH client. Check the command and exchange one invalid
// confirmation request over the real pipes. No network activity or system UI.
#include <windows.h>

#include <cstdio>
#include <string>
#include <string_view>

int main(int argc, char** argv) {
  if (argc < 4 || std::string_view(argv[argc - 2]) != "box") return 2;
  const std::string_view command(argv[argc - 1]);
  if (!command.contains("--public-url 'http://127.0.0.1:45678'") ||
      !command.ends_with(" -- '/data'")) {
    return 3;
  }
  std::puts("http://127.0.0.1:45678/#token=0123456789abcdef0123456789abcdef");
  if (!command.contains("--allow-delete") && !command.contains("--confirm-remote")) {
    std::fputs("read only\n", stderr);
    return 0;
  }
  if (!command.contains("--allow-delete --confirm-remote")) return 4;
  std::puts("maior-confirm 1234567890abcdef invalid-json");
  std::fflush(stdout);

  // A missing reply must fail the test instead of holding the parent open.
  const HANDLE input = ::GetStdHandle(STD_INPUT_HANDLE);
  const ULONGLONG deadline = ::GetTickCount64() + 5000;
  std::string reply;
  while (::GetTickCount64() < deadline) {
    DWORD count = 0;
    if (!::PeekNamedPipe(input, nullptr, 0, nullptr, &count, nullptr)) return 5;
    if (!count) {
      ::Sleep(10);
      continue;
    }
    char buffer[128]{};
    if (!::ReadFile(input, buffer, sizeof(buffer), &count, nullptr)) return 6;
    reply.append(buffer, count);
    if (reply.contains('\n')) break;
  }
  if (reply != "confirm 1234567890abcdef keep\n") return 7;
  std::fputs("refused malformed question\n", stderr);
  return 0;
}
