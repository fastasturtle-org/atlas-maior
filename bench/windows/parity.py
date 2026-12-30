"""Compare scan readers on generated NTFS trees. Print only aggregate measurements."""

import argparse
from collections import Counter
from dataclasses import replace
import http.client
import json
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys
import time
from urllib.parse import urlsplit


ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build/ntfs-parity"
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / "tests/desktop"))
from session_fixture import Pipe


def check(ok, reason):
    if not ok:
        raise RuntimeError(reason)


def selection(answer, requested, legacy):
    if legacy:
        check(requested == "walk" and "reader" not in answer, "unexpected legacy reader")
        return "walk", None
    reader = answer.get("reader")
    fallback = answer.get("fallback")
    check("fallback" in answer and reader in {"walk", "mft"}, "missing reader outcome")
    if reader == requested:
        check(fallback is None, "unexpected fallback on selected reader")
    else:
        check(requested == "mft" and reader == "walk", "unexpected reader change")
        check(isinstance(fallback, str) and re.fullmatch(r"[a-z0-9_-]{1,64}", fallback),
              "missing or invalid fallback code")
    return reader, fallback


def invoke(argv, cwd, env, data=None):
    command = subprocess.run(argv, cwd=cwd, env=env, input=data, capture_output=True,
                             creationflags=subprocess.CREATE_NO_WINDOW, timeout=120)
    check(command.returncode == 0, f"scanner or entry checker failed, exit {command.returncode}")
    return command.stdout


def scan(cli, root, env, requested, legacy, limit):
    flags = [] if legacy else ["--reader", requested]
    if limit is not None:
        flags.extend(["--files", str(limit)])
    reply = json.loads(invoke([cli, "scan", *flags, "--threads", "4", "--json", root.as_posix()], root, env))
    check(not reply.get("system_slept"), "system slept during a measurement")
    reader, fallback = selection(reply, requested, legacy)
    return reply, reader, fallback


def scoped(root, rows):
    return {path.relative_to(root).as_posix(): item for path, item in rows.items()
            if path == root or root in path.parents}


def credited(rows):
    # Match the tree's case-sensitive UTF-8 ordering, one component at a time.
    def order(name):
        return name.encode("utf-8").split(b"/")

    seen = set()
    result = rows.copy()
    for path in sorted(rows, key=order):
        entry = rows[path]
        if entry.kind != "F" or not entry.file_id:
            continue
        key = entry.volume, entry.file_id
        if key in seen:
            result[path] = replace(entry, allocated=0, logical=0, stored=0)
        seen.add(key)
    return result


def reference(rows):
    files = {path: e for path, e in rows.items() if e.kind != "D"}
    unique = {(e.volume, e.file_id) if e.kind == "F" and e.file_id else name: e
              for name, e in files.items()}
    # The walk takes the root's own allocation from its handle. Descendant
    # directory entries report zero on NTFS, even if an index uses space.
    allocated = sum(e.allocated for e in unique.values())
    total = {"allocated": rows["."].allocated + allocated,
             "logical": sum(e.logical for e in unique.values()), "files": len(files),
             "dirs": len(rows) - len(files) - 1}
    extra = {"extra_names": len(files) - len(unique),
             "extra_allocated": sum(e.allocated for e in files.values()) - allocated,
             "extra_logical": sum(e.logical for e in files.values()) - total["logical"]}
    directories = {"root_handle_bytes": rows["."].allocated,
                   "descendant_handle_bytes": sum(e.allocated for name, e in rows.items()
                                                  if name != "." and e.kind == "D")}
    return total, extra, directories


def compare_entries(root, expected, answer):
    # Keep case even on a case-insensitive volume. Include aliases as separate names.
    actual = {}
    faults = Counter()
    for item in answer["largest_files"]:
        try:
            relative = Path(item["path"]).relative_to(root).as_posix()
        except ValueError:
            faults["outside_scope"] += 1
            continue
        if relative in actual:
            faults["duplicate_path"] += 1
        actual[relative] = item["allocated"]
    charged = credited(expected)
    files = {path: e for path, e in charged.items() if e.kind != "D"}
    for path in actual.keys() - files.keys():
        faults["unexpected_entry"] += 1
    detail = {}
    for path, entry in files.items():
        if path not in actual:
            faults["missing_" + entry.case] += 1
            continue
        if actual[path] != entry.allocated:
            faults["allocation_" + entry.case] += 1
        item = detail.setdefault(entry.case, {"names": 0, "reader_bytes": 0, "handle_bytes": 0, "logical": 0})
        item["names"] += 1
        item["reader_bytes"] += actual[path]
        item["handle_bytes"] += expected[path].allocated
        item["logical"] += entry.logical
        if entry.case in ("sparse", "compressed"):
            item["storage_bytes"] = entry.stored
            if actual[path] != entry.stored:
                faults["physical_" + entry.case] += 1
    blocked = {name for name, row in expected.items() if row.case == "locked"}
    errors = {Path(err["path"]).relative_to(root).as_posix() for err in answer["errors"]
              if err["kind"] == "read_dir"}
    if errors != blocked or answer["error_count"] != len(blocked):
        faults["visibility_errors"] += 1
    totals, aliases, directories = reference(expected)
    directories["all_handles_bytes"] = totals["allocated"] + directories["descendant_handle_bytes"]
    directories["reader_minus_all_handles"] = answer["root"]["allocated"] - directories["all_handles_bytes"]
    for key, value in totals.items():
        if answer["root"][key] != value:
            faults["total_" + key] += 1
    children = {name for name, e in expected.items() if name != "." and "/" not in name and e.kind == "D"}
    listed = {row["name"]: row for row in answer["children"]}
    if children != listed.keys() or len(listed) != len(answer["children"]):
        faults["directory_membership"] += 1
    for name in children & listed.keys():
        inside = [e for path, e in charged.items() if path.startswith(name + "/")]
        direct = [e for e in inside if e.kind != "D"]
        counts = {"files": len(direct), "dirs": len(inside) - len(direct),
                  "allocated": sum(e.allocated for e in direct), "logical": sum(e.logical for e in direct)}
        if any(listed[name][k] != v for k, v in counts.items()):
            faults["directory_totals"] += 1
    return dict(faults), aliases, directories, detail


def check_probe(probe_result, expected, requested, reader):
    faults = {}
    if not probe_result["cancel_before"] or (requested == "walk" and not probe_result.get("cancel_during")):
        faults["cancellation"] = 1
    if not probe_result["cloud_tags"]:
        faults["cloud_tag_classification"] = 1
    for key, value in probe_result.items():
        if key.startswith(("wrong_", "missing_", "unexpected_")) and value:
            faults[key] = value
    if probe_result["reader"] != reader:
        faults["different_probe_reader"] = 1
    directories = sum(item.kind == "D" for item in expected.values())
    if probe_result.get("directory_ids") != directories:
        faults["directory_id_coverage"] = 1
    if requested == "walk" and probe_result.get("file_ids") != len(expected) - directories:
        faults["file_id_coverage"] = 1
    return faults


def parity(cli, probe, root, rows, env, requested, legacy):
    expected = scoped(root, rows)
    answer, reader, fallback = scan(cli, root, env, requested, legacy, len(expected) + 1)
    faults, aliases, directories, detail = compare_entries(root, expected, answer)
    if requested == "walk":
        summary, _, _ = scan(cli, root, env, requested, legacy, None)
        if "largest_files" in summary:
            faults["unexpected_summary_files"] = 1
        for field in ("root", "root_own", "children", "errors", "error_count"):
            if summary[field] != answer[field]:
                faults["summary_" + field] = 1
        manifest = "".join(f"{e.kind} {e.volume} {e.file_id} {e.allocated} {e.logical} {name}\n"
                           for name, e in credited(expected).items())
        probe_result = json.loads(invoke([probe, requested], root, env, manifest.encode("utf-8")))
        faults.update(check_probe(probe_result, expected, requested, reader))
    else:
        # Only the actual CLI can launch the helper. A separate probe cannot
        # attest to the identities or cancellation of that elevated scan.
        probe_result = {"file_id_check": "CLI reports paths and sizes only",
                        "cancel_during": "requires an interactive stop"}
    if root.name == "fixture":
        directories["scope_as_child"] = next((r["allocated"] for r in answer["children"]
                                               if r["name"] == "scope"), None)
    return {"requested": requested, "reader": reader, "fallback": fallback, "root": answer["root"],
            "expected_read_errors": 1, "read_errors": answer["error_count"],
            "per_case": detail, "per_name_minus_unique": aliases, "directory_space": directories,
            "entry_check": probe_result, "differences": faults}


def decoder_input(root, rows):
    # Send the raw sizes on every name. Expected charges stay out of the frames.
    ids, lines = {}, []
    rows = scoped(root, rows)
    charges = credited(rows)
    for name, entry in rows.items():
        key = ids.setdefault((entry.volume, entry.file_id), len(ids) + 1)
        kind = "X" if entry.case == "locked" else entry.kind
        allocated = 0 if entry.kind == "D" and name != "." else entry.allocated
        logical = 0 if entry.kind == "D" else entry.logical
        charge = charges[name]
        lines.append(f"{kind} {key} {allocated} {logical} {charge.allocated} {charge.logical} {name}\n")
    return "".join(lines).encode("utf-8")


def check_map(cli, root, env, totals, rows):
    helper = Pipe([cli, "serve", "--desktop", "--no-cache", "--threads", "4", "--", root.as_posix()], env)
    try:
        event = helper.event()
        check(event.get("event") == "ready", "no private test map")
        address = urlsplit(event["url"])
        check(address.hostname == "127.0.0.1" and address.port and address.fragment.startswith("token="),
              "unexpected private endpoint")
        def get(route):
            connection = http.client.HTTPConnection("127.0.0.1", address.port, timeout=5)
            try:
                connection.request("GET", "/api/v1/" + route, headers={"X-Maior-Token": address.fragment[6:]})
                response = connection.getresponse()
                check(response.status == 200, f"map endpoint failed, status {response.status}")
                return json.loads(response.read())
            finally:
                connection.close()

        deadline = time.monotonic() + 15
        status = get("status")
        while status["state"] == "scanning" and time.monotonic() < deadline:
            time.sleep(0.05)
            status = get("status")
        check(status["state"] == "ready" and status.get("review_enabled") and not status["delete_enabled"],
              "expected a ready review-only map")
        node = get("node?id=0")
        check(all(node[k] == v for k, v in totals.items()), "map root differs from CLI")
        check(not node["deletable"], "unexpected removal permission")
        listing = get("children?id=0")
        branch = next(r for r in listing["items"] if r["name"] == "scope")
        children = get(f"children?id={branch['id']}")
        files = {name: (e.allocated, e.logical) for name, e in credited(scoped(root, rows)).items()
                 if e.case in ("hard_link", "build_links", "independent_copy")}

        def verify_files(prefix, items):
            for item in items:
                path = prefix + item["name"]
                if path in files:
                    check(item["kind"] == 0 and item["files"] == 1 and
                          (item["allocated"], item["logical"]) == files.pop(path),
                          "incorrect linked file on the map")

        verify_files("", listing["items"])
        verify_files("scope/", children["items"])
        for folder in children["items"]:
            if folder["name"].startswith("bazel-"):
                verify_files("scope/" + folder["name"] + "/", get(f"children?id={folder['id']}")["items"])
        check(not files, "linked name missing from the map")
        check(all(not x["deletable"] for x in listing["items"] + children["items"]),
              "unexpected removal control on the test tree")
        junction = next(r for r in children["items"] if r["name"] == "junction")
        check(junction["kind"] != 1 and junction["allocated"] == 0, "junction exposed as a folder")
        denied = next(r for r in children["items"] if r["name"] == "locked")
        check(denied["kind"] == 1 and denied["files"] == 0 and denied["allocated"] == 0,
              "inaccessible child became visible")
        layout = get("treemap?id=0&w=960&h=640&min_px=3&max_rects=4000&label_w=1&label_h=1")
        check(layout["values"]["0"] == totals["allocated"], "map has a different byte total")
        return {"review_only": True, "map_total_matches": True, "junction_traversed": False,
                "link_sizes_match": True}
    finally:
        helper.close()


def summarize(samples):
    report = {}
    for (requested, actual, fallback), values in samples.items():
        label = "fallback" if fallback else actual
        report.setdefault(label, []).append({
            "requested": requested, "reader": actual, "fallback": fallback, "rounds": len(values),
            "median_ms": round(statistics.median(v[0] for v in values), 3),
            "median_peak_bytes": int(statistics.median(v[1] for v in values)),
        })
    return report


def timing(cli, root, env, readers, legacy, rounds):
    samples = {}
    reference_totals = None
    for i in range(rounds + 1):
        for requested in readers if i % 2 == 0 else reversed(readers):
            answer, actual, fallback = scan(cli, root, env, requested, legacy, 1)
            if fallback == "declined":
                raise RuntimeError("NTFS approval declined. No further fast scans will be requested.")
            total = answer["root"]
            if reference_totals is None:
                reference_totals = total
            check(total["files"] == 12288 and total["dirs"] == 4224 and
                  total["logical"] == 4096 * (37 + 4097) and answer["error_count"] == 0,
                  "unexpected synthetic timing fixture")
            check(total == reference_totals, "timed totals changed")
            if i:
                elapsed = answer["elapsed_ms"] - answer.get("approval_ms", 0)
                sample = elapsed, answer["usage"]["peak_memory_bytes"]
                check(sample[0] >= 0 and sample[1] > 0, "missing timing or memory")
                samples.setdefault((requested, actual, fallback), []).append(sample)
    return {"warmup_rounds": 1, "workers": 4, "root": reference_totals, "samples": summarize(samples)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=BUILD)
    parser.add_argument("--rounds", type=int, default=9)
    parser.add_argument("--check-decoder", action="store_true", help="Compare in-memory synthetic frames without a volume reader")
    parser.add_argument("--compare-mft", action="store_true", help="Also request the candidate reader on an authorized test host")
    args = parser.parse_args()
    if not 1 <= args.rounds <= 100:
        parser.error("--rounds must be between 1 and 100")
    from fixtures import fixture, timing_tree
    cli = args.build.resolve() / "src/maior.exe"
    probe = args.build.resolve() / "entries.exe"
    with fixture() as (base, root, branch, expected, skipped):
        home = base / "home"
        home.mkdir()
        env = dict(os.environ, HOME=home.as_posix())
        legacy = b"--reader" not in invoke([cli, "scan", "--help"], base, env)
        check(not (legacy and args.compare_mft), "this build has no reader selector")
        readers = ["walk", "mft"] if args.compare_mft else ["walk"]
        if not args.compare_mft:
            skipped.append("mft")
        report = {"filesystem": "NTFS", "legacy_walk": legacy, "skipped": skipped,
                  "cloud": "synthetic tags only", "inaccessible": "sharing violation"}
        failed = False
        for scope, folder in [("root", root), ("subtree", branch)]:
            report[scope] = {}
            for requested in readers:
                data = parity(cli, probe, folder, expected, env, requested, legacy)
                report[scope][requested] = data
                failed |= bool(data["differences"])
                if data["fallback"] == "declined":
                    raise RuntimeError("NTFS approval declined. No further fast scans will be requested.")
            if args.check_decoder:
                payload = decoder_input(folder, expected)
                decoded = json.loads(invoke([probe.with_name("decode.exe")], base, env, payload))
                same = decoded == report[scope]["walk"]["root"]
                report[scope]["synthetic_decoder"] = {"matches_walk": same, "cancel_before": True,
                                                       "summary_matches_files": True}
                failed |= not same
        for requested in readers:
            parent = report["root"][requested]["directory_space"]["scope_as_child"]
            if parent is not None:
                child = report["subtree"][requested]
                child["directory_space"]["standalone_minus_listed"] = child["root"]["allocated"] - parent
        report["map"] = check_map(cli, root, env, report["root"]["walk"]["root"], expected)
        report["timing"] = timing(cli, timing_tree(base), env, readers, legacy, args.rounds)
        print(json.dumps(report, indent=2))
        return int(failed)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as error:
        # Never echo command lines, temporary paths, event contents or an API reply.
        print(str(error) if isinstance(error, RuntimeError) else
              f"Parity check failed: {type(error).__name__} (code {getattr(error, 'winerror', '-')})", file=sys.stderr)
        sys.exit(2)
