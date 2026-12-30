"""Exercise one installed CLI with its desktop helper or a platform test driver.

Without --driver this uses private pipes only. A test driver is a separate
executable, never a product switch. It drives the installed window and replies
to each JSON line with {"ok": true} after observing the requested UI outcome.
See docs/desktop-session.md.
"""

import argparse
import json
import os
from pathlib import Path
from queue import Empty, Queue
import subprocess
import tempfile
from threading import Thread
import time
from urllib.parse import urlsplit


def check(condition, message):
    if not condition:
        raise RuntimeError(message)


class Pipe:
    def __init__(self, argv, env):
        self.events = Queue()
        self.process = subprocess.Popen(
            argv, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL, encoding="utf-8", bufsize=1,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        self.reader = Thread(target=self.read, daemon=True)
        self.reader.start()

    def read(self):
        try:
            for line in self.process.stdout:
                self.events.put(json.loads(line))
        except (ValueError, OSError):
            pass
        finally:
            self.events.put(None)

    def event(self, timeout=15):
        try:
            event = self.events.get(timeout=timeout)
        except Empty:
            raise RuntimeError("Timed out waiting for the window") from None
        check(isinstance(event, dict), "The helper exited or sent an invalid event")
        return event

    def send(self, action, window="", root=None):
        request = {"action": action, "window": window}
        if root is not None:
            request["root_path"] = root.as_posix()
        self.process.stdin.write(json.dumps(request) + "\n")
        self.process.stdin.flush()
        budget = 45 if action in ("cancel_scan", "cancel_larger_scan") else 25
        ok = self.event(timeout=budget).get("ok")
        if action == "cancel_scan" and ok is False:
            return False
        check(ok is True, f"Driver failed to verify {action}")
        return True

    def close(self):
        self.process.stdin.close()
        try:
            result = self.process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()
            raise RuntimeError("Helper did not stop on EOF") from None
        finally:
            self.reader.join(timeout=2)
            self.process.stdout.close()
        check(result == 0, "Helper exited with an error")


def exercise(cli, driver, folder, review):
    home = folder / "test home"
    home.mkdir()
    roots = {"a": folder / "Map A – 日本", "b": folder / "Map B"}
    for root in roots.values():
        root.mkdir()
        (root / "file").write_bytes(b"fixture")
    if review:
        for directory in ("build", "out"):
            (roots["a"] / directory).mkdir()
            (roots["a"] / directory / "file").write_bytes(b"unchanged")
    env = dict(os.environ, HOME=home.as_posix())
    windows = {}

    def run(*args, cwd=None):
        argv = [cli, *args]
        if "--json" not in argv:
            argv.append("--json")
        reply = subprocess.run(
            argv, env=env, cwd=cwd, capture_output=True, timeout=20,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        check(reply.returncode in (0, 3), "Unexpected CLI result")
        output = (reply.stdout + reply.stderr).lower()
        check(b"token" not in output and b"http://" not in output,
              "CLI output contained a browser credential or URL")
        return json.loads(reply.stdout)

    def sessions():
        result = run("status")
        check(result.get("schema") == "maior.status/1", "Unexpected status schema")
        return {s["root_path"]: s for s in result["sessions"]}

    def await_roots(*expected):
        paths = {roots[w].as_posix() for w in expected}
        deadline = time.monotonic() + 15
        while time.monotonic() < deadline:
            present = sessions()
            if set(present) == paths and all(s["state"] == "ready" for s in present.values()):
                return present
            time.sleep(0.1)
        raise RuntimeError("The live roots did not match the windows")

    def start(window):
        root = roots[window]
        if driver:
            driver.send("open", window, root)
            return
        helper = Pipe([cli, "serve", "--desktop", "--", str(root)], env)
        windows[window] = helper
        ready = helper.event()
        check(ready.get("event") == "ready" and ready.get("root_path") == root.as_posix(),
              "The helper did not open the requested folder")
        url = urlsplit(ready["url"])
        check(url.scheme == "http" and url.hostname == "127.0.0.1" and url.port and
              url.path == "/" and not url.query and url.fragment.startswith("token="),
              "Bad startup URL")

    def close(window):
        if driver:
            driver.send("close", window)
        else:
            windows.pop(window).close()

    await_roots()
    if driver:
        driver = Pipe([driver], env)
    try:
        if driver:
            driver.send("cancel_picker")
            await_roots()
        start("a")
        path = roots["a"].as_posix()
        first = await_roots("a")[path]
        check(first["scan_id"] is not None, "Missing ready scan")
        reopened = run("open", ".", "--json", "--wait", cwd=path)
        check(reopened["schema"] == "maior.open/1" and reopened["tree"] == first["tree"] and
              reopened["scan_id"] == first["scan_id"], "Open replaced the session or scan")
        if driver:
            driver.send("focus", "a")
        else:
            check(windows["a"].event() == {"event": "focus"}, "Missing focus event")
            duplicate = Pipe([cli, "serve", "--desktop", "--", path], env)
            try:
                reused = duplicate.event()
                check(reused.get("event") == "reused" and reused.get("tree") == first["tree"]
                      and "url" not in reused, "Duplicate owner or URL disclosure")
                check(windows["a"].event() == {"event": "focus"}, "Missing second focus event")
            finally:
                duplicate.close()
        start("b")
        both = await_roots("a", "b")
        if driver:
            check(first["delete_enabled"] and reopened["delete_enabled"] and both[path]["delete_enabled"],
                  "CLI reopen changed native confirmation mode")
            check(not both[roots["b"].as_posix()]["delete_enabled"], "CLI launch enabled deletion")
        if review:
            check(first["review_enabled"], "Local review is disabled")
            add = ["set", "add", "--tree", first["tree"], "--json", "--", "./build", "./out"]
            marks = run(*add, cwd=path)
            check(marks["schema"] == "maior.set.add/1" and
                  [row["result"] for row in marks["results"]] == ["added", "added"],
                  "Batch was not added")
            repeated = run(*add, cwd=path)
            check(repeated["revision"] == marks["revision"] and
                  [row["result"] for row in repeated["results"]] == ["present", "present"],
                  "A repeated request changed the review")
            listed = run("set", "list", "--tree", first["tree"])
            check(listed["places"] == 2 and listed["revision"] == marks["revision"],
                  "The review list changed unexpectedly")
            for directory in ("build", "out"):
                check((roots["a"] / directory / "file").read_bytes() == b"unchanged",
                      "Proposing a mark changed a file")
        close("b")
        check(await_roots("a")[path]["scan_id"] == first["scan_id"], "Closing B stopped A")
        if driver:
            if not driver.send("cancel_scan", "a"):
                # Retry only if the real CLI proves that a faster scan finished first.
                completed = await_roots("a")[path]
                check(completed["tree"] == first["tree"] and completed["scan_id"] > first["scan_id"],
                      "Stop failed without a completed rescan")
                driver.send("cancel_larger_scan", "a")
            check(path in sessions(), "Scan cancellation closed the window")
            driver.send("exit")
        else:
            close("a")
        await_roots()
    finally:
        for helper in windows.values():
            helper.close()
        if driver:
            driver.close()
    print("ok: open, reuse, focus, cancellation and ownership")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path, required=True)
    parser.add_argument("--driver", type=Path)
    parser.add_argument("--review", action="store_true", help="Exercise local review proposals")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="maior-window-") as tmp:
        exercise(args.cli.resolve(strict=True),
                 args.driver.resolve(strict=True) if args.driver else None, Path(tmp).resolve(),
                 args.review)


if __name__ == "__main__":
    main()
