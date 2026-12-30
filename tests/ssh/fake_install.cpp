// An isolated stand-in for OpenSSH. Never opens a connection or executes a supplied command.
#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <thread>

int main(int argc, char** argv) {
  if (argc < 4 || std::string_view(argv[argc - 3]) != "--") return 2;
  const char* home = std::getenv("HOME");
  if (!home) return 2;
  const std::filesystem::path dir(home);
  if (!dir.filename().string().starts_with("maior-test-") ||
      !std::filesystem::is_regular_file(dir / "fake-install"))
    return 2;
  const std::string_view host(argv[argc - 2]);
  const bool cli = host.starts_with("cli-");
  if (cli) {
    const auto calls = dir / "calls";
    const bool first = std::filesystem::file_size(calls) == 0;
    const bool upload = std::string_view(argv[argc - 1]).contains(" maior-install ");
    std::ofstream(calls, std::ios::app | std::ios::binary) << (upload ? "upload\n" : "connect\n");
    if (!upload) {
      if (host == "cli-denied") return 255;
      if (host == "cli-still-old") return 125;
      if (first && host != "cli-running" && host != "cli-compatible") {
        if (host == "cli-old") return 125;
        if (host == "cli-broken") return 126;
        return 127;
      }
      std::puts("http://127.0.0.1:45679/#token=0123456789abcdef0123456789abcdef");
      return host == "cli-running" ? 127 : 0;
    }
    if (host == "cli-refused") return 80;
  }
  {
    std::ofstream args(dir / "args", std::ios::binary);
    for (int i = 1; i < argc; ++i) args << argv[i] << '\n';
  }
  if (host == "unsupported") return 80;
  if (host == "denied") {
    std::fputs("private diagnostic\n", stderr);
    return 255;
  }
#if defined(_WIN32)
  (void)::_setmode(::_fileno(stdin), _O_BINARY);
#endif
  std::cout << "banner\nmaior-upload/1 ";
  if (cli)
    std::cout << std::ifstream(dir / "fake-install").rdbuf();
  else if (host == "unknown")
    std::cout << "x86_64 extra";
  else
    std::cout << (host == "arm" ? "aarch64" : "x86_64");
  std::cout << '\n' << std::flush;
  if (host == "stalled") {
    std::ofstream(dir / "stalled") << "ready";
    std::this_thread::sleep_for(std::chrono::seconds(30));
    return 2;
  }
  if (cli)
    std::cin.ignore(std::numeric_limits<std::streamsize>::max());
  else
    std::ofstream(dir / "received", std::ios::binary) << std::cin.rdbuf();
  if (host == "checksum") return 85;
  if (host == "version") return 86;
  return 0;
}
