from dataclasses import replace
import json
from pathlib import Path
import unittest
from unittest.mock import patch

import parity
from fixtures import Entry, fixture


ROOT = Path("C:/generated")
FILE = Entry("hard_link", "F", 1, 9001, 4096, 81, 4096, 2)
DIRECTORY = Entry("folder", "D", 1, 2002, 4096, 0, 4096, 1)


class ComparisonTests(unittest.TestCase):
    def setUp(self):
        self.rows = {".": DIRECTORY, "mixed": replace(DIRECTORY, file_id=2003),
                     "mixed/source": FILE, "Alias": FILE}
        self.answer = {
            "root": {"files": 2, "dirs": 1, "allocated": 8192, "logical": 81},
            "root_own": {"files": 1, "dirs": 1, "allocated": 8192, "logical": 81},
            "children": [{"name": "mixed", "files": 1, "dirs": 0, "allocated": 0, "logical": 0}],
            "largest_files": [{"path": "C:/generated/Alias", "allocated": 4096},
                              {"path": "C:/generated/mixed/source", "allocated": 0}],
            "errors": [], "error_count": 0,
        }

    def compare(self):
        return parity.compare_entries(ROOT, self.rows, self.answer)

    def test_walk_keeps_both_visible_names_and_only_root_directory_space(self):
        faults, aliases, directories, _ = self.compare()
        self.assertFalse(faults)
        self.assertEqual(aliases, {"extra_names": 1, "extra_allocated": 4096, "extra_logical": 81})
        self.assertEqual(directories["reader_minus_all_handles"], -4096)
        self.assertEqual(directories["root_handle_bytes"], 4096)
        self.assertEqual(directories["descendant_handle_bytes"], 4096)

    def test_per_name_bytes_and_wrong_owner_fail_separately(self):
        self.answer["largest_files"][1]["allocated"] = 4096
        self.answer["children"][0].update(allocated=4096, logical=81)
        self.answer["root"].update(allocated=12288, logical=162)
        self.assertEqual(self.compare()[0], {"allocation_hard_link": 1, "directory_totals": 1,
                                             "total_allocated": 1, "total_logical": 1})
        self.answer["root"].update(allocated=8192, logical=81)
        self.answer["largest_files"][0]["allocated"] = 0
        self.assertEqual(self.compare()[0], {"allocation_hard_link": 2, "directory_totals": 1})

    def test_first_path_uses_case_sensitive_utf8_components(self):
        # U+E000 precedes U+10000 in UTF-8. UTF-16 would reverse them.
        for first, later in [("\ue000", "\U00010000"), ("\ue000/z", "\U00010000/a"),
                             ("build/leaf", "build.zip"), ("Z.bin", "a.bin")]:
            with self.subTest(first=first, later=later):
                charged = parity.credited({later: FILE, first: FILE})
                self.assertEqual(charged[first], FILE)
                self.assertEqual((charged[later].allocated, charged[later].logical), (0, 0))

    def test_keep_distinct_files_with_equal_sizes_and_missing_or_partial_ids(self):
        rows = {".": DIRECTORY, "x": FILE, "new_volume": replace(FILE, volume=2),
                "new_id": replace(FILE, file_id=FILE.file_id + (1 << 32)),
                "unknown1": replace(FILE, file_id=0), "unknown2": replace(FILE, file_id=0),
                "junction": replace(FILE, kind="J")}
        self.assertEqual(parity.credited(rows), rows)
        total, aliases, _ = parity.reference(rows)
        self.assertEqual(aliases["extra_names"], 0)
        self.assertEqual(total, {"files": 6, "dirs": 0, "allocated": 7 * 4096, "logical": 6 * 81})

    def test_build_aliases_and_nested_scope_use_independent_handle_sizes(self):
        with fixture() as (_, root, branch, expected, _):
            full = parity.scoped(root, expected)
            nested = parity.scoped(branch, expected)
            source = full["alias.bin"]
            copy = full["scope/copy.bin"]
            self.assertEqual(source.links, 3)
            self.assertTrue(source.file_id != copy.file_id)
            self.assertEqual(source.logical, copy.logical)
            output = full["scope.zip"]
            self.assertEqual(output.links, 513)
            self.assertGreater(output.allocated, 0)
            for rows, winner, count in [(full, "scope/bazel-00/Z.bin", 513),
                                        (nested, "bazel-00/Z.bin", 512)]:
                charged = parity.credited(rows)
                links = {name: e for name, e in charged.items() if e.case == "build_links"}
                self.assertEqual(len(links), count)
                self.assertTrue(links[winner] == output)
                self.assertEqual(sum(e.allocated for e in links.values()), output.allocated)
                self.assertEqual(sum(e.logical for e in links.values()), output.logical)
            self.assertEqual(parity.credited(full)["scope/data.bin"].logical, 0)
            self.assertTrue(parity.credited(nested)["data.bin"] == source)
            self.assertTrue(parity.credited(nested)["copy.bin"] == copy)

    def test_summary_does_not_request_file_records_or_hide_changed_totals(self):
        rows = {ROOT / path: entry for path, entry in self.rows.items()}
        full = dict(self.answer, reader="walk", fallback=None)
        summary = dict(full, root=dict(full["root"], logical=162))
        del summary["largest_files"]
        probe = {"reader": "walk", "directory_ids": 2, "file_ids": 2,
                 "cancel_before": True, "cancel_during": True, "cloud_tags": True}
        with patch.object(parity, "invoke", side_effect=map(json.dumps, [full, summary, probe])) as invoke:
            data = parity.parity("cli", "probe", ROOT, rows, {}, "walk", False)
        self.assertIn("--files", invoke.call_args_list[0].args[0])
        self.assertNotIn("--files", invoke.call_args_list[1].args[0])
        self.assertEqual(data["differences"], {"summary_root": 1})

    def test_case_or_wrong_parent_cannot_hide_behind_equal_totals(self):
        for path in ["C:/generated/alias", "C:/generated/mixed/Alias"]:
            self.answer["largest_files"][0]["path"] = path
            faults, *_ = self.compare()
            self.assertEqual(faults, {"unexpected_entry": 1, "missing_hard_link": 1})

    def test_synthetic_stream_remaps_ids_and_stays_inside_the_scope(self):
        rows = {ROOT / path: entry for path, entry in self.rows.items()}
        rows[ROOT.parent / "other"] = FILE
        encoded = parity.decoder_input(ROOT, rows).decode()
        self.assertNotIn("9001", encoded)
        self.assertNotIn("other", encoded)
        self.assertNotIn(str(ROOT), encoded)
        aliases = [line.split() for line in encoded.splitlines() if line.startswith("F ")]
        self.assertEqual(len(aliases), 2)
        self.assertEqual(len({entry[1] for entry in aliases}), 1)
        self.assertTrue(all(entry[2:4] == ["4096", "81"] for entry in aliases))
        self.assertEqual({e[-1]: e[4:6] for e in aliases}, {"Alias": ["4096", "81"],
                                                           "mixed/source": ["0", "0"]})
        self.assertIn("D 1 4096 0 4096 0 .", encoded)
        self.assertIn("D 2 0 0 4096 0 mixed", encoded)

    def test_outside_or_changed_allocations_are_counted_without_paths(self):
        self.answer["largest_files"][0]["path"] = "C:/other/secret"
        self.answer["largest_files"][1]["allocated"] = 4096
        faults, *_ = self.compare()
        self.assertEqual(faults["outside_scope"], 1)
        self.assertEqual(faults["allocation_hard_link"], 1)
        self.assertNotIn("secret", json.dumps(self.compare()))

    def test_lost_identity_and_cancellation_fail_independently(self):
        probe = {"reader": "walk", "directory_ids": 2, "file_ids": 2, "wrong_file_ids": 1,
                 "cancel_before": False, "cancel_during": True, "cloud_tags": True}
        self.assertEqual(parity.check_probe(probe, self.rows, "walk", "walk"),
                         {"wrong_file_ids": 1, "cancellation": 1})
        probe.update(cancel_before=True, file_ids=1, wrong_file_ids=0, wrong_directory_ids=1)
        self.assertEqual(parity.check_probe(probe, self.rows, "walk", "walk"),
                         {"wrong_directory_ids": 1, "file_id_coverage": 1})

    def test_reader_outcomes_are_explicit_and_never_report_fallback_text(self):
        self.assertEqual(parity.selection({}, "walk", True), ("walk", None))
        self.assertEqual(parity.selection({"reader": "mft", "fallback": None}, "mft", False), ("mft", None))
        for reply in [{}, {"reader": "walk", "fallback": None},
                      {"reader": "walk", "fallback": "C:/other/secret"},
                      {"reader": "mft", "fallback": "denied"}]:
            with self.assertRaises(RuntimeError):
                parity.selection(reply, "mft", False)

    def test_human_approval_is_outside_the_measured_scan(self):
        answer = {"root": {"files": 12288, "dirs": 4224, "logical": 16932864, "allocated": 33742848},
                  "error_count": 0, "elapsed_ms": 4001, "approval_ms": 3900, "usage": {"peak_memory_bytes": 1000}}
        with patch.object(parity, "scan", return_value=(answer, "mft", None)):
            result = parity.timing(None, None, {}, ["mft"], False, 1)
        self.assertEqual(result["samples"]["mft"][0]["median_ms"], 101)

    def test_balanced_pairs_keep_fallback_out_of_candidate_measurements(self):
        requests = []

        def fake_scan(cli, root, env, requested, legacy, limit):
            requests.append(requested)
            fallback = "denied" if len(requests) == 3 else None
            response = {
                "root": {"files": 12288, "dirs": 4224, "logical": 16932864, "allocated": 33742848},
                "error_count": 0, "elapsed_ms": 100 if fallback else 10,
                "usage": {"peak_memory_bytes": 1000},
            }
            return response, "walk" if fallback else requested, fallback

        with patch.object(parity, "scan", fake_scan):
            result = parity.timing(None, None, {}, ["walk", "mft"], False, 2)
        self.assertEqual(requests, ["walk", "mft", "mft", "walk", "walk", "mft"])
        self.assertEqual(result["samples"]["walk"][0]["rounds"], 2)
        self.assertEqual(result["samples"]["mft"][0]["rounds"], 1)
        self.assertEqual(result["samples"]["mft"][0]["median_ms"], 10)
        self.assertEqual(result["samples"]["fallback"][0]["fallback"], "denied")


if __name__ == "__main__":
    unittest.main()
