# The macOS development runner

The optional runner lets you grant Full Disk Access to one locally signed
app for diagnostics. Normal scans and the desktop app work independently.
Use a trusted checkout. Processes running under your account can request
operations from the runner, so enable it only if you need that access.

The runner handles four operations. It can probe its permissions, scan,
benchmark or start a map server. It takes one request at a time from
`~/.local/state/maior/runner/` and exits when the operation finishes.

## One-time setup

Follow the [certificate, installation and permission steps](runner-setup.md).
The installer uses the code-signing identity `dirtree local signing` and the
bundle identifier `local.maior.runner`. Review the planned installation with
`scripts/install-runner.sh --dry-run` before making changes.

## Use

```
maior runner probe [--json]
maior runner scan ~ [--json] [--threads N] [--files N]
maior runner bench ~ [--runs N] [--cold --tool NAME] [--threads N]
maior runner serve ~ [--no-open] [--threads N] [--port N] [--public-url URL]
                       [--token-file FILE] [--allow-delete] [--no-cache]
build/release/src/maior-bench ~ --runner
```

Each form accepts `--timeout SECS`. Default timeouts are 60 seconds for
the probe, 3,600 for a scan and 21,600 for a benchmark. For `serve`, the
client waits up to 60 seconds for a URL and then stays open until stopped.

The runner starts its bundled server with `--no-open`. The client reads
the startup URL, removes the temporary result, prints the URL and opens
the browser unless `--no-open` was requested. Keep the URL private.
Ctrl+C ends the session. While serving a map, the runner declines other
requests as busy.

The runner uses a separate preview cache. Use `--no-cache` to skip
reading and writing a preview on this run. See [saved data](permissions.md#saved-data).

The server receives the requested port, local proxy URL and removal mode.
With `--allow-delete`, each permanent removal still needs [native
confirmation](permissions.md#review-and-permanent-removal).

For `--token-file` the client reads or creates the file, then sends the
token in its request. The runner temporarily writes it to `serve-token`
in the state directory and deletes that file when the URL is ready.
The runner rejects symlinked state directories and uses mode 0700 for
the directory and 0600 for its files. The log lives at
`~/.local/state/maior/runner/runner.log`. Keep requests, results and logs private.

The runner benchmarks the CLI in its bundle. Reinstall after a rebuild
when comparing versions.

## Remove

End active runner sessions and unload the LaunchAgent.

```sh
launchctl bootout gui/$(id -u)/local.maior.runner
tccutil reset SystemPolicyAllFiles local.maior.runner
```

Remove `~/Library/LaunchAgents/local.maior.runner.plist` and
`~/Applications/AtlasMaiorRunner.app`. Review and remove the runner's
state directory if you no longer need its logs. Keep any signing
certificate still used by another app.
