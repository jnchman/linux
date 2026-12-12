#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Replay a parked ANE request with runtime PM resuming its DART suppliers first."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "drivers/accel/ane/ane_h16_backend.c"

MOCK = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>

#define READ_ONCE(x) (x)
#define guard(x) (void)
struct device { int refs, error, gets; };
struct platform { bool sys_parent; };
struct ane_h16_device {
	struct device *dev, *power[1];
	struct { struct platform *soc; } boot;
	struct { bool quarantined; } session;
	bool parked, in_sleep, rpm_enabled;
};
static struct device sys, engine;
static struct platform soc;
static int ane_h16_lock, verify_error, checks;
static bool shared, refuse_wake;

static int pm_runtime_resume_and_get(struct device *dev)
{
	dev->gets++;
	if (dev == &engine && shared) {
		/* The supplier may touch registers before the consumer callback. */
		assert(sys.refs && checks && (!verify_error || verify_error == -EOPNOTSUPP));
	}
	if (!dev->error)
		dev->refs++;
	return dev->error;
}

static int apple_pmgr_ps_verify_state(struct device *dev, bool on)
{
	assert(dev == &sys && on && sys.refs);
	checks++;
	return verify_error;
}

static void pm_runtime_put_sync(struct device *dev)
{
	assert(dev->refs > 0);
	dev->refs--;
}

#define pm_runtime_put_sync_suspend pm_runtime_put_sync
#define pm_runtime_put_autosuspend pm_runtime_put_sync
#define pm_runtime_mark_last_busy(dev) ((void)(dev))
static void ane_h16_unpark(struct ane_h16_device *h)
{
	if (!refuse_wake)
		h->parked = false;
}
"""

CASES = r"""
static void run(bool rpm, bool parent, int power, int verify, int resume, int expected)
{
	struct ane_h16_device h = {
		.dev = &engine, .power = { &sys }, .boot.soc = &soc,
		.rpm_enabled = rpm, .parked = true,
	};
	bool held = false;

	sys = (struct device){ .error = power };
	engine = (struct device){ .error = resume };
	soc.sys_parent = parent;
	shared = rpm && !parent;
	verify_error = verify;
	checks = 0;
	assert(ane_h16_session_wake(&h, &held) == expected);
	assert(held == !expected && h.parked == !!expected);
	assert(sys.refs == 0 && sys.gets == shared);
	assert(checks == (shared && !power));
	assert(engine.gets == (!shared || (!power && (!verify || verify == -EOPNOTSUPP))));
	assert(engine.refs == held);
	if (held)
		ane_h16_wake_put(&h);
	assert(!engine.refs);
}

int main(void)
{
	run(true, false, 0, 0, 0, 0);
	run(true, false, -EIO, 0, 0, -EIO);
	run(true, false, 0, -ETIMEDOUT, 0, -ETIMEDOUT);
	run(true, false, 0, -EPERM, 0, -EPERM);
	run(true, false, 0, -EOPNOTSUPP, 0, 0);
	run(true, false, 0, 0, -EAGAIN, -EAGAIN);
	run(true, true, -EIO, 0, 0, 0);
	run(false, false, -EIO, 0, 0, 0);
	/* System sleep won the race after the PM core resumed the suppliers. */
	refuse_wake = true;
	run(true, false, 0, 0, 0, -EAGAIN);
	puts("PASS: ANE runtime supplier ordering and reference balance");
}
"""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--mutation", choices=("direct-resume", "lost-put", "ignore-timeout"))
    mutation = parser.parse_args().mutation
    src = SOURCE.read_text()
    start = src.index("static int ane_h16_runtime_get(")
    end = src.index("\n}", src.index("static int ane_h16_session_wake(", start)) + 2
    unit = src[start:end]
    if mutation:
        old, new = {
            "direct-resume": ("ret = ane_h16_runtime_get(h);",
                              "ret = pm_runtime_resume_and_get(h->dev);"),
            "lost-put": ("pm_runtime_put_sync(sys);", ""),
            "ignore-timeout": ("ret == -EOPNOTSUPP", "ret < 0"),
        }[mutation]
        assert unit.count(old) == 1
        unit = unit.replace(old, new)
    with tempfile.TemporaryDirectory() as tmp:
        host = Path(tmp) / "wake.c"
        exe = host.with_suffix("")
        host.write_text(MOCK + unit + CASES)
        subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
                       ["-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                        "-fsanitize=address,undefined", str(host), "-o", str(exe)], check=True)
        os.execv(exe, [str(exe)])


if __name__ == "__main__":
    main()
