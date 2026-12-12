# SPDX-License-Identifier: GPL-2.0-only OR MIT
"""Synthetic fixtures only. No collectors, kernel interfaces or processes."""

import contextlib
import copy
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import matched_power as power

NS = 10**9


def fixture(role="baseline", pair=1, repetition=1, watts=10):
    return {
        "version": 1, "role": role, "pair": pair, "repetition": repetition,
        "software": {"kernel": role, "loader": "rev1", "config_sha256": "a" * 64,
                     "dt_sha256": "b" * 64},
        "delta": ["kernel"], "collector": "v1", "board": "T6031/J516C",
        "workload": "synthetic", "revision": "r1", "phase": "paced", "seed": 1,
        "warmup_s": 30, "unit": "frame", "work": 3, "errors": 0,
        "latency_ns": [110, 130, 120], "tolerance_pct": 5, "interval": 5, "seconds": 60,
        "context": {
            "source": "battery", "port": "internal", "ac_online": False,
            "charge_band": 70, "charging": "discharging", "profile": "balanced",
            "mode": "3456x2234", "refresh_mhz": 60000, "hdr": False,
            "brightness": 50, "content": "static", "peripherals": "none",
            "ambient_mc": 21000, "start_mc": 35000, "manual": ["ambient_mc", "content"],
        },
        "samples": [[n * NS, n * NS, n * NS, watts * 10**6, 0, -9_000_000]
                    for n in range(0, 61, 5)],
    }


def block(index=1, delta=-1):
    return [fixture(role, pair, index, 10 + (delta if role == "trial" else 0))
            for role, pair in (("baseline", 1), ("trial", 1), ("trial", 2), ("baseline", 2))]


class SchemaTests(unittest.TestCase):
    def test_constant_signed_and_optional(self):
        report = fixture()
        result = power.metrics(report)
        self.assertEqual(result["system_W"], 10)
        self.assertAlmostEqual(result["system_Wh"], 1 / 6)
        self.assertEqual(result["system_J_per_work"], 200)
        self.assertEqual(result["battery_Wh"], -0.15)
        self.assertEqual(result["latency_ns"], {"p50": 120, "p95": 130, "p99": 130})
        for row in report["samples"]:
            row[4] = None
        self.assertIsNone(power.metrics(report)["input_W"])
        report["samples"][0][4] = 0
        with self.assertRaises(ValueError):
            power.metrics(report)

    def test_ramp_nonuniform(self):
        report = fixture()
        for i, row in enumerate(report["samples"]):
            row[3] = (i + 1) * 10**6
        self.assertEqual(power.metrics(report)["system_W"], 7)
        report["samples"][1][:3] = [6 * NS] * 3
        self.assertAlmostEqual(power.metrics(report)["system_W"], 7 - 1 / 60)

    def test_integer_deadlines_both_edges(self):
        for sign in (-1, 1):
            report = fixture()
            row = report["samples"][1]
            row[:3] = [5 * NS + sign * NS] * 3
            power.metrics(report)
            row[:3] = [row[0] + sign] * 3
            with self.assertRaises(ValueError):
                power.metrics(report)

    def test_reject_malformed_without_indexing(self):
        for key, value in [("samples", []), ("samples", [[]] * 13), ("samples", [None] * 13),
                           ("interval", True), ("seconds", 60.0), ("version", True), ("work", -1),
                           ("board", " "), ("seed", float("inf")), ("context", None),
                           ("delta", ["anything"]), ("latency_ns", [1, True, 2])]:
            with self.subTest(key=key, value=value), self.assertRaises(ValueError):
                power.metrics(dict(fixture(), **{key: value}))

    def test_reject_row_and_clock_errors(self):
        for col, value in [(0, False), (0, -1), (1, 5 * NS - 1), (2, 4 * NS),
                           (3, 0), (3, 1.0), (3, float("nan")), (4, 5), (5, 5)]:
            report = fixture()
            report["samples"][1][col] = value
            with self.subTest(col=col, value=value), self.assertRaises(ValueError):
                power.metrics(report)
        report = fixture()
        report["samples"][1][0] -= power.MAX_SKEW_NS + 1
        with self.assertRaises(ValueError):
            power.metrics(report)

    def test_source_contradiction_missing_context_and_invalid_types(self):
        for key, value in [("ac_online", True), ("ac_online", 0), ("charging", "charging"),
                           ("hdr", "off"), ("brightness", True), ("profile", ""),
                           ("manual", ["invented"]), ("peripherals", [])]:
            report = fixture()
            report["context"][key] = value
            with self.subTest(key=key), self.assertRaises(ValueError):
                power.metrics(report)
        report = fixture()
        del report["context"]["mode"]
        with self.assertRaises(ValueError):
            power.metrics(report)

    def test_strict_json(self):
        for text in ['{"x":1,"x":1}', '{"x":{"a":0,"a":2}}', '[NaN]', '[Infinity]', '[1e999]']:
            with self.assertRaises(ValueError):
                power.loads(text)

    def test_recompute_stale_metrics(self):
        report = fixture()
        report["metrics"] = power.metrics(report)
        power.metrics(report)
        report["samples"][4][3] += 1
        with self.assertRaises(ValueError):
            power.metrics(report)

    def test_charging_phase_and_drift_limit(self):
        report = fixture()
        report["context"].update(source="ac", port="usb-c", ac_online=True, charging="charging")
        for row in report["samples"]:
            row[4:] = [15_000_000, 4_000_000]
        report["samples"][1][2] -= power.MAX_CLOCK_DRIFT_NS
        result = power.metrics(report)
        self.assertEqual((result["system_W"], result["input_W"], result["battery_W"]), (10, 15, 4))
        report["samples"][1][2] -= 1
        with self.assertRaises(ValueError):
            power.metrics(report)
        report["samples"][1][2] = 5 * NS
        report["samples"][2][5] = -1
        with self.assertRaises(ValueError):
            power.metrics(report)

    def test_idle_has_no_work_denominator(self):
        result = power.metrics(dict(fixture(), work=0, latency_ns=[], phase="idle"))
        self.assertIsNone(result["system_J_per_work"])
        self.assertIsNone(result["latency_ns"])


class PairingTests(unittest.TestCase):
    def test_pair_matching_and_inversion(self):
        a, b = block()[:2]
        self.assertEqual(power.compare(a, b)["system_W_delta"], -1)
        with self.assertRaises(ValueError):
            power.compare(b, a)
        for changed in [dict(b, work=2, latency_ns=[1, 2]), dict(b, pair=2),
                        dict(b, context=dict(b["context"], ambient_mc=24000)),
                        dict(b, software=dict(b["software"], loader="other"))]:
            with self.assertRaises(ValueError):
                power.compare(a, changed)

    def test_incomplete_or_duplicate_blocks(self):
        records = block()
        for bad in ([], records[:3], records[::-1], records * 2,
                    [records[i] for i in (0, 1, 3, 2)]):
            with self.assertRaises(ValueError):
                power.compare_blocks(bad)
        self.assertEqual(set(power.compare_blocks(records)), {"pairs"})

    def test_balanced_resampling_seed_and_performance(self):
        records = [r for i in range(1, 9) for r in block(i, -(1 + i % 3))]
        result = power.compare_blocks(records)
        self.assertEqual(result, power.compare_blocks(records))
        self.assertEqual(len(result["pairs"]), 16)
        self.assertEqual(result["median_delta_W"], -2)
        self.assertTrue(result["power_savings_supported"])
        self.assertTrue(result["energy_per_work_supported"])
        for key, val in (("errors", 1), ("latency_ns", [110, 120, 140])):
            bad = copy.deepcopy(records)
            bad[1][key] = val
            rejected = power.compare_blocks(bad)
            self.assertFalse(rejected["power_savings_supported"])
            self.assertFalse(rejected["energy_per_work_supported"])

    def test_lower_power_can_cost_more_per_work_item(self):
        records = [r for i in range(1, 7) for r in block(i)]
        for r in records:
            if r["role"] == "trial":
                r["samples"][-1][:3] = [61 * NS] * 3
                for row in r["samples"]:
                    row[3] = 9_900_000
        result = power.compare_blocks(records)
        pair = result["pairs"][0]
        self.assertEqual(pair["baseline"]["system_J_per_work"], 200)
        self.assertAlmostEqual(pair["trial"]["system_J_per_work"], 201.3)
        self.assertNotIn("savings_supported", result)
        self.assertTrue(result["power_savings_supported"])
        self.assertFalse(result["energy_per_work_supported"])
        self.assertAlmostEqual(result["ci95_J_per_work"][0], 1.3)

    def test_idle_power_only(self):
        records = [dict(r, work=0, latency_ns=[], phase="idle")
                   for i in range(1, 7) for r in block(i)]
        result = power.compare_blocks(records)
        self.assertTrue(result["power_savings_supported"])
        self.assertIsNone(result["energy_per_work_supported"])

    def test_zero_and_uncertain_delta(self):
        for deltas in ([0] * 8, [-1] * 5 + [1] * 3):
            records = [r for i, d in enumerate(deltas, 1) for r in block(i, d)]
            self.assertFalse(power.compare_blocks(records)["power_savings_supported"])

    def test_no_software_change_cannot_support_savings(self):
        records = [r for i in range(1, 9) for r in block(i)]
        for r in records:
            r["software"]["kernel"] = "same"
        self.assertFalse(power.compare_blocks(records)["power_savings_supported"])

    def test_paired_resampling_preserves_block_dependence(self):
        records = [r for i in range(1, 9) for r in block(i)]
        for r in records:
            if r["role"] == "trial" and r["pair"] == 2:
                for row in r["samples"]:
                    row[3] = 11_000_000
        self.assertEqual(power.compare_blocks(records)["ci95_W"], [0, 0])

    def test_pooling_unmatched_blocks(self):
        records = block() + block(2)
        for row in records[4:]:
            row["phase"] = "sustained"
        with self.assertRaises(ValueError):
            power.compare_blocks(records)

    def test_cli_rejects_sysfs_before_lookup(self):
        # Both links really lead to local fixtures. Simulate sysfs targets
        # for resolvers and trap metadata and file access before any syscall.
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            data = root / "data"
            data.mkdir()
            parent, leaf = root / "parent", root / "leaf"
            parent.symlink_to(data)
            leaf.symlink_to(data / "runs.json")
            targets = {parent: "/sys/mock", leaf: "/sys/mock/runs.json"}
            readlink = os.readlink

            def fake_target(path, *args, **kwargs):
                if Path(path) in targets:
                    return targets[Path(path)]
                return readlink(path, *args, **kwargs)

            def guard(func):
                def checked(path, *args, **kwargs):
                    if not isinstance(path, int):
                        parts = Path(path).parts
                        if parts and (parts[0] == "sys" or parts[1:2] == ("sys",)):
                            self.fail(f"attempted {func.__name__} {path}")
                    return func(path, *args, **kwargs)
                return checked

            with contextlib.ExitStack() as stack:
                stack.enter_context(mock.patch("os.readlink", fake_target))
                for name, func in (("os.stat", os.stat), ("os.lstat", os.lstat),
                                   ("os.open", os.open), ("io.open", io.open),
                                   ("builtins.open", open)):
                    stack.enter_context(mock.patch(name, guard(func)))
                stack.enter_context(contextlib.redirect_stderr(io.StringIO()))
                for command in ("metrics", "compare"):
                    report = block() if command == "compare" else fixture()
                    (data / "runs.json").write_text(json.dumps(report))
                    for path in (parent / "runs.json", leaf, "/sys/mock", "//sys/mock",
                                 root / ".." / root.name / "data" / "runs.json"):
                        with self.subTest(command=command, path=path):
                            with self.assertRaises(SystemExit) as error:
                                power.main([command, str(path)])
                            self.assertEqual(error.exception.code, 2)

    def test_cli_is_offline(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            files = [root / name for name in ("baseline", "trial", "runs")]
            for path, report in zip(files, [*block()[:2], block()]):
                path.write_text(json.dumps(report))
            original = os.open

            def guarded_open(name, flags, **kwargs):
                self.assertTrue(flags & os.O_NOFOLLOW)
                self.assertEqual("dir_fd" in kwargs, name != "/")
                self.assertEqual(name, expected.pop(0))
                return original(name, flags, **kwargs)

            for command, paths, key in (("metrics", files[:1], "system_W"),
                                        ("compare", files[:2], "system_W_delta"),
                                        ("compare", files[2:], "pairs")):
                expected = [part for path in paths for part in path.absolute().parts]
                output = io.StringIO()
                with mock.patch("os.open", guarded_open), \
                        mock.patch.object(Path, "open", side_effect=AssertionError), \
                        mock.patch("subprocess.Popen", side_effect=AssertionError), \
                        mock.patch.object(Path, "glob", side_effect=AssertionError), \
                        contextlib.redirect_stdout(output):
                    power.main([command, *map(str, paths)])
                self.assertEqual(expected, [])
                self.assertIn(key, json.loads(output.getvalue()))


class AdapterTests(unittest.TestCase):
    def setUp(self):
        self.now = 0
        self.spec = fixture()
        del self.spec["samples"]
        self.fs = mock.Mock()
        self.fs.labels.return_value = [("Total System Power", "rail")]
        self.fs.read.side_effect = {"rail": 10_000_000, "input": 0, "battery": -9_000_000}.get
        self.fs.context.return_value = {"brightness": 50, "ac_online": False,
                                        "charging": "discharging", "charge_band": 70}
        self.fs.context.return_value.update(mode="3456x2234", refresh_mhz=60000, hdr=False)
        self.runner = mock.Mock(return_value="balanced")

    def sleep(self, seconds):
        self.now += round(seconds * NS)

    def record(self):
        return power.record(self.spec, fs=self.fs, run=self.runner, sleep=self.sleep,
                            boottime_ns=lambda: self.now, monotonic_ns=lambda: self.now)

    def test_missing_display_context(self):
        self.fs.context.return_value.pop("mode", None)
        self.fs.context.return_value.pop("hdr", None)
        with self.assertRaises(ValueError):
            self.record()

    def test_injected_recording(self):
        result = self.record()
        self.assertEqual(result["samples"], fixture()["samples"])
        self.assertEqual(result["metrics"]["system_W"], 10)
        self.assertEqual(self.runner.call_count, 13)

    def test_missing_duplicate_labels_and_timeout(self):
        for count in (0, 2):
            self.fs.labels.return_value = [("Total System Power", "rail")] * count
            with self.assertRaises(ValueError):
                self.record()
        self.fs.labels.return_value = [("Total System Power", "rail")]
        self.runner.side_effect = TimeoutError
        with self.assertRaises(TimeoutError):
            self.record()

    def test_context_drift(self):
        self.runner.side_effect = ["balanced", "power-saver"]
        with self.assertRaises(ValueError):
            self.record()


if __name__ == "__main__":
    unittest.main()
