#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "cli/args.h"
#include "ssh/remote_command.h"

namespace maior::cli {

using ssh::kRemoteBinary;
using ssh::kRemoteBroken;
using ssh::kRemoteMissing;
using ssh::kRemoteOtherVersion;
using ssh::shell_word;
using ssh::version_text;

// The command line that ssh runs on the host: checks the binary and its version, then starts
// `maior serve --exit-on-eof` on 127.0.0.1:<remote_port>, with the local origin as its public
// URL.
[[nodiscard]] std::string ssh_remote_command(const SshArgs& args, std::uint16_t remote_port,
                                             std::string_view origin, std::string_view version);

int run_ssh(const SshArgs& args);

}  // namespace maior::cli
