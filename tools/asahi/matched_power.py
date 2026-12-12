#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only OR MIT
"""Offline, paired system-power qualification, schema version 1.

Use 'metrics FILE' on one report, 'compare A B' on one pair or
'compare FILE' on an array in acquisition order. Each independent repetition
is ABBA, with two increasing pair numbers. Predeclare the software fields
allowed to change in delta. Compare each workload phase separately.
Use regular files without symlinks or '..' components outside /sys.
power_savings_supported tests average watts only. Use energy_per_work_supported
for joules per completed unit. It is null when no work was completed.

Rows contain start and end BOOTTIME offsets, end MONOTONIC offset (all ns),
then system, adapter and signed battery power (µW, positive into battery).
Optional adapter and battery channels may be null for a whole run.
See tests/test_matched_power.py for a complete synthetic example.
"""

import argparse
import json
import math
import os
from pathlib import Path
import random
import re
import stat
from statistics import median

NS = 10**9
MAX_SKEW_NS = 50_000_000
MAX_CLOCK_DRIFT_NS = 5_000_000
MIN_BLOCKS = 6
RESAMPLES = 4096
SEED = 6031
SOFTWARE = {"kernel", "loader", "config_sha256", "dt_sha256"}
CONTEXT = {
    "source", "port", "ac_online", "charge_band", "charging", "profile",
    "mode", "refresh_mhz", "hdr", "brightness", "content", "peripherals",
    "ambient_mc", "start_mc", "manual",
}
OBSERVED = {"brightness", "mode", "refresh_mhz", "hdr", "ac_online", "charge_band", "charging"}
SPEC = {
    "version", "role", "pair", "repetition", "software", "delta", "collector",
    "board", "workload", "revision", "phase", "seed", "warmup_s", "unit",
    "work", "errors", "latency_ns", "tolerance_pct", "interval", "seconds", "context",
}
MATCH = SPEC - {"role", "software", "errors", "latency_ns"}
CHANNELS = ("system", "input", "battery")


def require(condition, why):
    if not condition:
        raise ValueError(why)


def integer(value, low=0, high=2**63 - 1):
    require(type(value) is int and low <= value <= high, "invalid integer or range")


def text(value):
    require(type(value) is str and value.strip(), "expected nonempty string")


def names(values, allowed):
    require(type(values) is list and all(type(s) is str and s in allowed for s in values)
            and len(values) == len(set(values)), "invalid or repeated field name")


def loads(data):
    """Read strict JSON, including rejecting duplicate keys inside nested objects."""
    def unique(pairs):
        result = dict(pairs)
        require(len(result) == len(pairs), "duplicate JSON key")
        return result

    def finite(token):
        value = float(token)
        require(math.isfinite(value), "non-finite JSON number")
        return value

    return json.loads(data, object_pairs_hook=unique, parse_constant=finite, parse_float=finite)


def validate_spec(spec):
    require(type(spec) is dict and spec.keys() == SPEC, "invalid version 1 fields")
    integer(spec["version"], 1, 1)
    for field in ("board", "collector", "workload", "revision", "unit"):
        text(spec[field])
    require(spec["role"] in ("baseline", "trial"), "invalid role")
    require(spec["phase"] in ("idle", "paced", "sustained", "recovery"), "invalid phase")
    for field in ("pair", "repetition", "warmup_s"):
        integer(spec[field], 1)
    for field in ("seed", "errors", "work"):
        integer(spec[field])
    integer(spec["tolerance_pct"], 0, 100)
    integer(spec["interval"], 1, 30)
    integer(spec["seconds"], 60, 86400)
    require(spec["seconds"] % spec["interval"] == 0, "interval must divide duration")
    latency = spec["latency_ns"]
    require(type(latency) is list and len(latency) == spec["work"], "missing latency data")
    require(spec["work"] or spec["phase"] in ("idle", "recovery"), "no completed work")
    for ns in latency:
        integer(ns, 1)

    software = spec["software"]
    require(type(software) is dict and software.keys() == SOFTWARE, "invalid software revisions")
    for key, value in software.items():
        text(value)
        if key.endswith("_sha256"):
            require(re.fullmatch("[a-f0-9]{64}", value), "invalid SHA-256 digest")
    names(spec["delta"], SOFTWARE)

    ctx = spec["context"]
    require(type(ctx) is dict and ctx.keys() == CONTEXT, "incomplete context")
    for field in ("port", "profile", "mode", "content", "peripherals"):
        text(ctx[field])
    for field in ("ac_online", "hdr"):
        require(type(ctx[field]) is bool, "expected boolean " + field)
    integer(ctx["charge_band"], 0, 100)
    integer(ctx["brightness"], 0, 100)
    integer(ctx["refresh_mhz"], 1)
    for field in ("ambient_mc", "start_mc"):
        integer(ctx[field], -100000, 200000)
    names(ctx["manual"], CONTEXT - {"manual"})
    require(ctx["source"] == ("ac" if ctx["ac_online"] else "battery"), "AC/source conflict")
    require(ctx["charging"] in ("charging", "discharging", "steady"), "invalid battery phase")
    require(ctx["ac_online"] or ctx["charging"] == "discharging", "battery source conflict")


def validate_rows(rows, spec):
    interval = spec["interval"] * NS
    count = spec["seconds"] // spec["interval"] + 1
    require(type(rows) is list and len(rows) == count, "incomplete samples")
    previous = previous_mono = -1
    ctx = spec["context"]
    availability = None
    for i, row in enumerate(rows):
        require(type(row) is list and len(row) == 6, "expected six sample fields")
        start, end, mono, system, adapter, battery = row
        for offset in (start, end, mono):
            integer(offset)
        require(previous < start <= end and mono > previous_mono, "unordered samples")
        require(end - start <= MAX_SKEW_NS, "excessive read skew")
        require(abs(end - mono) <= MAX_CLOCK_DRIFT_NS, "clock drift or suspend")
        require(abs(end - i * interval) * 5 <= interval, "missed sampling deadline")
        previous, previous_mono = end, mono
        integer(system, 1)
        present = (adapter is not None, battery is not None)
        require(availability is None or present == availability, "channel availability changed")
        availability = present
        if adapter is not None:
            integer(adapter)
            require(ctx["ac_online"] or adapter == 0, "input power on battery")
        if battery is not None:
            integer(battery, -(2**63))
            phase = ctx["charging"]
            require((phase == "discharging" and battery <= 0)
                    or (phase == "charging" and battery >= 0)
                    or (phase == "steady" and battery == 0), "battery phase changed")


def quantiles(latency):
    if not latency:
        return None
    values = sorted(latency)
    return {f"p{p}": values[(len(values) * p - 1) // 100] for p in (50, 95, 99)}


def metrics(report):
    """Integrate the actual end-of-read intervals, retaining signed channel energy."""
    require(type(report) is dict and "samples" in report, "missing samples")
    spec = {k: v for k, v in report.items() if k not in ("samples", "metrics")}
    validate_spec(spec)
    rows = report["samples"]
    validate_rows(rows, spec)
    elapsed = rows[-1][1] - rows[0][1]
    result = {"elapsed_s": elapsed / NS, "latency_ns": quantiles(spec["latency_ns"])}
    for col, name in enumerate(CHANNELS, 3):
        if rows[0][col] is None:
            result[name + "_W"] = result[name + "_Wh"] = None
            continue
        area = sum((b[1] - a[1]) * (a[col] + b[col]) for a, b in zip(rows, rows[1:]))
        joules = area / (2 * NS * 10**6)
        result[name + "_Wh"] = joules / 3600
        result[name + "_W"] = area / (2 * elapsed * 10**6)
        if name == "system":
            result["system_J_per_work"] = joules / spec["work"] if spec["work"] else None
    if "metrics" in report:
        # Exact canonical comparison also distinguishes booleans from numeric 0/1.
        expected = json.dumps(result, sort_keys=True, allow_nan=False)
        require(json.dumps(report["metrics"], sort_keys=True, allow_nan=False) == expected,
                "stale or invalid stored metrics")
    return result


def compare(a, b):
    """Return a single matched baseline/trial pair, without inferring savings."""
    x, y = metrics(a), metrics(b)
    require((a["role"], b["role"]) == ("baseline", "trial"), "inverted roles")
    for key in MATCH:
        require(a[key] == b[key], "unmatched " + key)
    for key in SOFTWARE - set(a["delta"]):
        require(a["software"][key] == b["software"][key], "undeclared software change")
    for key in CHANNELS:
        require((x[key + "_W"] is None) == (y[key + "_W"] is None), "unmatched channels")
    performance_ok = b["errors"] <= a["errors"]
    for key, value in (x["latency_ns"] or {}).items():
        performance_ok &= y["latency_ns"][key] * 100 <= value * (100 + a["tolerance_pct"])
    energy_delta = y["system_J_per_work"] - x["system_J_per_work"] if a["work"] else None
    return {"pair": a["pair"], "repetition": a["repetition"], "baseline": x, "trial": y,
            "system_W_delta": y["system_W"] - x["system_W"], "performance_ok": performance_ok,
            "system_J_per_work_delta": energy_delta}


def interval(blocks, key):
    """Use the same sequence of whole-block draws for each outcome."""
    rng = random.Random(SEED)
    estimates = sorted(median(pair[key] for _ in blocks for pair in rng.choice(blocks))
                       for _ in range(RESAMPLES))
    return [estimates[RESAMPLES // 40], estimates[-1 - RESAMPLES // 40]]


def compare_blocks(reports):
    """Bootstrap whole ABBA blocks so correlated pairs always travel together."""
    require(type(reports) is list and reports and len(reports) % 4 == 0, "incomplete ABBA")
    pairs, blocks, repetitions = [], [], set()
    for n in range(0, len(reports), 4):
        a, b, c, d = reports[n:n + 4]
        first, second = compare(a, b), compare(d, c)
        require(a["pair"] < d["pair"] and a["repetition"] == d["repetition"], "invalid ABBA")
        require(a["repetition"] not in repetitions, "duplicate repetition")
        repetitions.add(a["repetition"])
        for r, reference in ((a, reports[0]), (b, reports[1]), (c, reports[1]), (d, reports[0])):
            for key in (MATCH - {"pair", "repetition"}) | {"software"}:
                require(r[key] == reference[key], "unmatched block " + key)
        pairs.extend([first, second])
        blocks.append((first, second))
    result = {"pairs": pairs}
    if len(blocks) < MIN_BLOCKS:
        return result
    changed = reports[0]["software"] != reports[1]["software"]
    eligible = changed and all(p["performance_ok"] for p in pairs)
    watts = interval(blocks, "system_W_delta")
    result.update(median_delta_W=median(p["system_W_delta"] for p in pairs),
                  ci95_W=watts, seed=SEED, resamples=RESAMPLES,
                  power_savings_supported=eligible and watts[1] < 0,
                  energy_per_work_supported=None)
    if reports[0]["work"]:
        energy = interval(blocks, "system_J_per_work_delta")
        result.update(median_delta_J_per_work=median(p["system_J_per_work_delta"] for p in pairs),
                      ci95_J_per_work=energy, energy_per_work_supported=eligible and energy[1] < 0)
    return result


def record(spec, *, fs, run, sleep, boottime_ns, monotonic_ns):
    """Inject all I/O. fs.labels() yields (label, key), fs.read(key) returns µW.

    fs.context() supplies observed display and supply settings. The runner
    returns a profile string. The caller supplies the warmup, work outcomes
    and manual conditions. Missing optional channels return None.
    """
    validate_spec(spec)
    labels = {}
    for name, key in fs.labels():
        text(name)
        require(name not in labels, "duplicate power label")
        labels[name] = key
    require("Total System Power" in labels, "missing system power label")
    rail = labels["Total System Power"]
    start, mono = boottime_ns(), monotonic_ns()
    rows = []
    for offset in range(0, spec["seconds"] + 1, spec["interval"]):
        sleep(max(0, start + offset * NS - boottime_ns()) / NS)
        observed = fs.context()
        require(type(observed) is dict and OBSERVED <= observed.keys() <= CONTEXT,
                "missing observed context")
        profile = run(["powerprofilesctl", "get"], timeout=3)
        text(profile)
        require(profile.strip() == spec["context"]["profile"], "profile changed")
        for key, value in observed.items():
            expected = spec["context"][key]
            require(type(value) is type(expected) and value == expected, "context drift: " + key)
        begin = boottime_ns() - start
        values = [fs.read(key) for key in (rail, "input", "battery")]
        rows.append([begin, boottime_ns() - start, monotonic_ns() - mono, *values])
    report = dict(spec, samples=rows)
    report["metrics"] = metrics(report)
    return report


def read_report(path):
    """Pin each directory and read the checked leaf without following links."""
    parts = path.absolute().parts[1:]
    require(parts and parts[0] != "sys" and ".." not in parts, "expected offline data files")
    directory = os.O_PATH | os.O_DIRECTORY | os.O_NOFOLLOW
    parent = os.open("/", directory)
    try:
        for name in parts[:-1]:
            child = os.open(name, directory, dir_fd=parent)
            os.close(parent)
            parent = child
        flags = os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK
        fd = os.open(parts[-1], flags, dir_fd=parent)
    finally:
        os.close(parent)
    try:
        require(stat.S_ISREG(os.fstat(fd).st_mode), "expected a regular data file")
        with os.fdopen(fd, encoding="utf-8", closefd=False) as stream:
            return loads(stream.read())
    finally:
        os.close(fd)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(required=True, dest="command")
    commands.add_parser("metrics").add_argument("files", nargs=1, type=Path)
    commands.add_parser("compare").add_argument("files", nargs="+", type=Path)
    args = parser.parse_args(argv)
    try:
        reports = [read_report(path) for path in args.files]
        if args.command == "metrics":
            result = metrics(reports[0])
        elif len(reports) == 2:
            result = compare(*reports)
        else:
            result = compare_blocks(reports[0] if len(reports) == 1 else reports)
        print(json.dumps(result, indent=2, allow_nan=False))
    except (ValueError, OSError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
