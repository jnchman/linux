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
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define lockdep_assert_held(x) ((void)(x))
struct device { int refs, error, gets; void *pm_domain; };
struct platform { bool sys_parent; };
struct ane_h16_device {
	struct device *dev, *power[1], *dart[3];
	unsigned int powered;
	bool idle_sys_held;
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

static void pm_runtime_get_noresume(struct device *dev)
{
	assert(dev->refs > 0);
	dev->refs++;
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

static void test_idle(void)
{
	struct device dart[3] = {};
	struct ane_h16_device h = {
		.dev = &engine, .power = { &sys }, .boot.soc = &soc,
		.dart = { dart, dart + 1, dart + 2 },
	};
	int domain;

	soc.sys_parent = false;
	sys = (struct device){ .refs = 1 };
	ane_h16_idle_hold_sys(&h);
	assert(!h.idle_sys_held);
	h.powered = 1;
	ane_h16_idle_hold_sys(&h);
	assert(!h.idle_sys_held);
	sys.pm_domain = &domain;
	for (unsigned int i = 0; i < ARRAY_SIZE(dart); i++) {
		ane_h16_idle_hold_sys(&h);
		assert(!h.idle_sys_held && sys.refs == 1);
		dart[i].pm_domain = &domain;
	}
	soc.sys_parent = true;
	ane_h16_idle_hold_sys(&h);
	assert(!h.idle_sys_held && sys.refs == 1);
	soc.sys_parent = false;

	for (int i = 0; i < 100; i++) {
		ane_h16_idle_hold_sys(&h);
		ane_h16_idle_hold_sys(&h);
		assert(h.idle_sys_held && sys.refs == 2);
		pm_runtime_put_sync(&sys); /* Engine drops its active reference. */
		assert(sys.refs == 1);
		if (i % 2) /* New power-up, or system sleep while parked. */
			assert(!pm_runtime_resume_and_get(&sys));
		ane_h16_idle_put_sys(&h);
		ane_h16_idle_put_sys(&h);
		assert(!h.idle_sys_held && sys.refs == i % 2);
		if (!sys.refs)
			assert(!pm_runtime_resume_and_get(&sys));
	}
}

int main(void)
{
	test_idle();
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
    parser.add_argument("--mutation", choices=("direct-resume", "lost-put", "ignore-timeout",
                                             "leak-idle", "wrong-parent", "partial-match"))
    mutation = parser.parse_args().mutation
    src = SOURCE.read_text()
    start = src.index("static int ane_h16_runtime_get(")
    end = src.index("\n}", src.index("static int ane_h16_session_wake(", start)) + 2
    helpers = src[src.index("static void ane_h16_idle_hold_sys("):src.index("static void ane_h16_unpark(")]
    unit = helpers + src[start:end]
    if mutation:
        old, new = {
            "direct-resume": ("ret = ane_h16_runtime_get(h);",
                              "ret = pm_runtime_resume_and_get(h->dev);"),
            "leak-idle": ("pm_runtime_put_sync(h->power[0]);", ""),
            "wrong-parent": ("!h->powered || h->boot.soc->sys_parent", "!h->powered"),
            "partial-match": ("i < ARRAY_SIZE(h->dart)", "i < ARRAY_SIZE(h->dart) - 1"),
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
