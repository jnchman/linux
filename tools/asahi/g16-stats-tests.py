#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only OR MIT
"""Compile and execute G16 qualified telemetry (agx_stats / gpu_freq) host tests."""

import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def extract_block(text: str, marker: str) -> str:
    start = text.index(marker)
    idx = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[idx] == "{") - (text[idx] == "}")
        idx += 1
    return text[start:idx]


def extract_chip_powered(hw_text: str, chip: str) -> str:
    m_mod = re.search(rf"pub\(crate\) mod {chip}\s*\{{(.*?)\n\}}", hw_text, re.S)
    if not m_mod:
        raise RuntimeError(f"mod {chip} missing in g16/hw.rs")
    m = re.search(r"^\s*powered:\s*([^,\n]+),\s*$", m_mod.group(1), re.M)
    if not m:
        raise RuntimeError(f"powered missing in g16/hw.rs {chip}::LAYOUT")
    return m.group(1).strip()


def mutate_chip_powered(hw_text: str, chip: str, old: str, new: str) -> str:
    m_mod = re.search(rf"(pub\(crate\) mod {chip}\s*\{{.*?\n\}})", hw_text, re.S)
    if not m_mod:
        raise RuntimeError(f"mod {chip} missing in g16/hw.rs")
    old_mod = m_mod.group(1)
    new_mod = old_mod.replace(f"powered: {old},", f"powered: {new},", 1)
    assert new_mod != old_mod
    return hw_text.replace(old_mod, new_mod, 1)


def extract_chip_protocol(hw_text: str, chip: str) -> str:
    m_mod = re.search(rf"pub\(crate\) mod {chip}\s*\{{(.*?)\n\}}", hw_text, re.S)
    if not m_mod:
        raise RuntimeError(f"mod {chip} missing in g16/hw.rs")
    m = re.search(r"^\s*telemetry_protocol:\s*([^,\n]+),\s*$", m_mod.group(1), re.M)
    if not m:
        raise RuntimeError(f"telemetry_protocol missing in g16/hw.rs {chip}::CONFIG")
    return m.group(1).strip().replace("crate::g17::telemetry::", "telemetry::")


def mutate_chip_protocol(hw_text: str, chip: str) -> str:
    m_mod = re.search(rf"(pub\(crate\) mod {chip}\s*\{{.*?\n\}})", hw_text, re.S)
    if not m_mod:
        raise RuntimeError(f"mod {chip} missing in g16/hw.rs")
    old_mod = m_mod.group(1)
    new_mod = old_mod.replace(
        "telemetry_protocol: crate::g17::telemetry::Protocol::PSTATE_8MS,",
        "telemetry_protocol: crate::g17::telemetry::Protocol::NONE,",
        1,
    )
    assert new_mod != old_mod
    return hw_text.replace(old_mod, new_mod, 1)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument(
        "--mutation",
        choices=(
            "drop-t8132-protocol",
            "drop-t6030-protocol",
            "set-t6030-powered-638",
            "drop-register-qualified",
            "drop-sleep-guard",
            "drop-handoff-guard",
            "allow-gated-clock",
            "accept-stopped-clock",
            "error-as-gate",
            "held-as-gate",
            "lose-gate",
            "lose-cutoff",
            "ignore-recovery",
        ),
    )
    args = ap.parse_args()

    hw_text = (ROOT / "drivers/gpu/drm/asahi/g16/hw.rs").read_text()
    driver_text = (ROOT / "drivers/gpu/drm/asahi/driver.rs").read_text()
    g16_stats_text = (ROOT / "drivers/gpu/drm/asahi/g16/stats.rs").read_text()
    boot_text = (ROOT / "drivers/gpu/drm/asahi/g16/boot.rs").read_text()
    g17_stats_text = (ROOT / "drivers/gpu/drm/asahi/g17/stats.rs").read_text()
    telemetry_path = ROOT / "drivers/gpu/drm/asahi/g17/telemetry.rs"

    if args.mutation == "drop-t8132-protocol":
        hw_text = mutate_chip_protocol(hw_text, "t8132")
    elif args.mutation == "drop-t6030-protocol":
        hw_text = mutate_chip_protocol(hw_text, "t6030")
    elif args.mutation == "set-t6030-powered-638":
        hw_text = mutate_chip_powered(hw_text, "t6030", "None", "Some(0x638)")
    elif args.mutation == "drop-register-qualified":
        probe = extract_block(driver_text, "pub(crate) fn probe_g16")
        mutated_probe = probe.replace(
            "crate::sysfs_exports::register_qualified(",
            "crate::sysfs_exports::register(",
            1,
        )
        assert mutated_probe != probe
        driver_text = driver_text.replace(probe, mutated_probe, 1)
    elif args.mutation == "drop-sleep-guard":
        mutated = g16_stats_text.replace(
            "if self.0.sleeping.load(Ordering::Acquire) {",
            "if false {",
            1,
        )
        assert mutated != g16_stats_text
        g16_stats_text = mutated
    elif args.mutation == "allow-gated-clock":
        g16_stats_text = g16_stats_text.replace(" && !idle_power_off {", " {", 1)
    elif args.mutation == "accept-stopped-clock":
        g16_stats_text = g16_stats_text.replace("observed.filter(|&state| state != 0)", "observed", 1)
    elif args.mutation == "drop-handoff-guard":
        fn = extract_block(boot_text, "pub(crate) fn observed_pstate")
        mutated_fn = fn.replace(
            "self.while_powered(regs::Regs::pstate)",
            "self.regs.pstate().map(Some)",
            1,
        )
        assert mutated_fn != fn
        boot_text = boot_text.replace(fn, mutated_fn, 1)

    t8132_protocol = extract_chip_protocol(hw_text, "t8132")
    t6030_protocol = extract_chip_protocol(hw_text, "t6030")
    t6030_powered_none = extract_chip_powered(hw_text, "t6030") == "None"
    probe_g16 = extract_block(driver_text, "pub(crate) fn probe_g16")
    read_firmware = extract_block(g16_stats_text, "fn read_firmware")
    observed_pstate = extract_block(boot_text, "pub(crate) fn observed_pstate")

    qualify_state = extract_block(g16_stats_text, "fn qualify_state")
    state_freqs_struct = extract_block(g17_stats_text, "pub(crate) struct StateFrequencies")
    state_freqs_impl = extract_block(g17_stats_text, "impl StateFrequencies")
    reports_pstate_fn = extract_block(g17_stats_text, "pub(crate) const fn reports_pstate")
    qualify_fn = extract_block(g17_stats_text, "pub(crate) fn qualify")
    qualify_fn = qualify_fn.replace("super::telemetry::", "telemetry::")
    reports_pstate_fn = reports_pstate_fn.replace("super::telemetry::", "telemetry::")

    has_register_qualified = "crate::sysfs_exports::register_qualified(" in probe_g16
    has_sleep_guard = "self.0.sleeping.load(Ordering::Acquire)" in read_firmware
    has_handoff_guard = "self.while_powered(regs::Regs::pstate)" in observed_pstate

    # Run the actual reader with a recovery notification delivered by the drain itself.
    event = (ROOT / "drivers/gpu/drm/asahi/g16/event.rs").read_text()
    recovery = (ROOT / "drivers/gpu/drm/asahi/g16/recovery.rs").read_text()
    driver = (ROOT / "drivers/gpu/drm/asahi/g16/mod.rs").read_text()
    poll = (ROOT / "drivers/gpu/drm/asahi/g16/poll.rs").read_text()
    if args.mutation == "error-as-gate":
        driver = driver.replace("Err(_) => PowerObservation::ReadError", "Err(_) => PowerObservation::Gated")
    elif args.mutation == "held-as-gate":
        driver = driver.replace("=> PowerObservation::Stopped", "=> PowerObservation::Gated")
    elif args.mutation == "lose-gate":
        driver = driver.replace("=> PowerObservation::Gated", "=> PowerObservation::Stopped")
    elif args.mutation == "lose-cutoff":
        event = event.replace("self.stats_cutoff = Some(producer);", "self.stats_cutoff = None;")
    elif args.mutation == "ignore-recovery":
        read_firmware = read_firmware.replace("|| firmware.new_recovery()", "")
    activity = poll[poll.index("#[derive(Clone, Copy, Default)]\npub(super) struct Activity"):
                    poll.index("/// Compact POD snapshot")].replace("pub(super)", "pub")
    reader_test = r"""
use std::sync::atomic::AtomicU32;
@ACTIVITY@
fn check_activity() {
    let mut a = Activity::new(10);
    a.submit(false);
    a.submit(true);
    a.edge(30, false, true, (0, 0, 0));
    a.edge(70, true, true, (0, 0, 0));
    a.edge(110, true, true, (1, 0, 0));
    a.edge(130, true, true, (1, 1, 0));
    a.edge(150, true, false, (1, 1, 1));
    a.edge(160, true, true, (1, 1, 1));
    a.edge(170, false, true, (1, 1, 1));
    assert_eq!((a.attempts, a.refused), (2, 1));
    assert_eq!((a.covered_ns, a.idle_ns, a.unknown_ns), (70, 30, 90));
    let p = PollCounts::default();
    p.request(PollReason::Drain);
    p.request(PollReason::Decay);
    p.execute();
    assert_eq!(p.requested[0].load(Ordering::Relaxed), 1);
    assert_eq!(p.executed[0].load(Ordering::Relaxed), 0);
    assert_eq!(p.executed[1].load(Ordering::Relaxed), 1);
}
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::cell::Cell;
use telemetry::{Telemetry, STALE};
mod engine { pub fn now_ns() -> u64 { 1 } }
mod device { pub struct Device; }
mod bindings { pub unsafe fn ktime_get() -> i64 { 1 } }
fn mb() {}
fn wmb() {}
macro_rules! dev_warn { ($dev:expr, $($token:tt)*) => { let _ = $dev; } }
type Result<T = (), E = ()> = std::result::Result<T, E>;
const STATE_READ: usize = 0;
const STATE_WRITE: usize = 1;
const RING_SLOTS: u32 = 8;
struct State { read: Cell<u32>, write: u32 }
impl State {
    fn r32(&self, addr: usize) -> Result<u32> {
        Ok(if addr == STATE_READ { self.read.get() } else { self.write })
    }
    fn w32(&self, addr: usize, value: u32) -> Result {
        assert_eq!(addr, STATE_READ);
        self.read.set(value);
        Ok(())
    }
}
struct Ring { state: State, records: Vec<[u32; 18]> }
impl Ring { fn stats_ring(&self) -> &Self { self } }
struct Config { telemetry_protocol: Protocol }
struct Shared { state: Lock, crashed: AtomicBool, orphaned: AtomicBool, sleeping: AtomicBool }
struct Lock(std::cell::RefCell<Option<Box<Firmware>>>);
impl Lock {
    fn lock(&self) -> std::cell::RefMut<'_, Option<Box<Firmware>>> { self.0.borrow_mut() }
}
#[derive(Default)]
struct Events {
    observations: [u64; 4], invalidations: u64, observation_unknown: bool,
    recovery_started_ns: Option<u64>, last_statistics: Option<[u32; 18]>,
    recovery_statistics: u32, errors: u32, stats_quarantined: bool,
    telemetry: Telemetry, stats_max_age_ns: u64, stats_suspended: bool,
    stats_powered: bool, stats_epoch: u64, stats_discard: bool,
    stats_cutoff: Option<u32>, stats_events: u32, stats_seen_tags: u64,
    stats_last_util_ticks: Option<u64>, stats_util_delta_ticks: Option<u64>,
}
impl Events {
    fn indices(ring: &Ring) -> Result<(u32, u32)> {
        Ok((ring.state.read.get(), ring.state.write))
    }
    fn words(ring: &Ring, index: u32) -> Result<[u32; 18]> {
        ring.records.get(index as usize).copied().ok_or(())
    }
    @METHODS@
}
#[derive(Default)]
struct Recovery { statistics_seen: u32, errors_seen: u32 }
impl Recovery { fn failed(&self) -> Option<()> { None } }
#[derive(Default)]
struct Flags { sleeping: AtomicBool, sleep_epoch: AtomicU64 }
type Row = Result<Option<u32>>;
struct Session { shared: Flags, gate: bool, script: [Row; 2], reads: Cell<usize> }
impl Session {
    fn idle_power_off(&self) -> bool { self.gate }
    fn observed_pstate(&self) -> Row {
        let index = self.reads.get();
        self.reads.set(index+1);
        self.script[index]
    }
}
struct Firmware { events: Events, recovery: Recovery, session: Session, channels: Ring }
impl Firmware {
    @NEW_RECOVERY@
    fn recovery_pending(&self) -> Result<bool> { Ok(self.new_recovery()) }
    @OBSERVE@
    fn drain_statistics_only(&mut self) -> Result {
        self.events.drain_statistics(&device::Device, &self.channels)
    }
}
struct Reader(Shared, Config, Option<StateFrequencies>, bool);
impl Reader {
    @READ@
    @READ_FIRMWARE@
}
fn fixture(script: [Row; 2], gate: bool, kinds: &[u32]) -> Reader {
    let session = Session { shared: Flags::default(), gate, script, reads: Cell::new(0) };
    let events = Events { stats_powered: true, stats_max_age_ns: 16_000_000, ..Events::default() };
    let records = kinds.iter().map(|&kind| {
        let mut words = [0; 18];
        words[0] = kind;
        words[6] = 55;
        words
    }).collect();
    let channels = Ring { state: State { read: Cell::new(0), write: kinds.len() as u32 }, records };
    let firmware = Firmware { events, recovery: Recovery::default(), session, channels };
    let state = Lock(std::cell::RefCell::new(Some(Box::new(firmware))));
    let shared = Shared { state, crashed: false.into(), orphaned: false.into(), sleeping: false.into() };
    let table = StateFrequencies::new([0,338,618,796,924,1056,1182,1312,1380].into_iter());
    Reader(shared, Config { telemetry_protocol: Protocol::NONE }, table, gate)
}
fn check_reader() {
    let active = Ok(Some(8));
    let reader = fixture([active; 2], false, &[0x13]);
    let view = reader.read();
    assert_eq!((view.pstate_status, view.pstate, view.achieved_frequency_hz), (VALID, 8, 1_380_000_000));
    assert_eq!((view.util_status, view.device), (VALID, 55));
    for failed in [Err(()), Ok(Some(0)), Ok(None)] {
        for rows in [[failed; 2], [active, failed], [failed, active]] {
            let reader = fixture(rows, false, &[0x13]);
            let view = reader.read();
            assert_ne!(view.util_status, VALID, "false idle for {rows:?}");
            assert_eq!(view.pstate_status, UNAVAILABLE);
            let mut state = reader.0.state.lock();
            let fw = state.as_mut().unwrap();
            assert_eq!(fw.session.reads.get(), 2);
            assert_eq!(fw.channels.state.read.get(), 1);
            assert_ne!(fw.events.read_statistics(20_000_000).util_status, VALID);
            fw.session.script = [active; 2];
            fw.session.reads.set(0);
            drop(state);
            assert_ne!(reader.read().util_status, VALID);
            let mut state = reader.0.state.lock();
            let fw = state.as_mut().unwrap();
            fw.channels.records.push(fw.channels.records[0]);
            fw.channels.state.write = 2;
            fw.session.reads.set(0);
            drop(state);
            let view = reader.read();
            assert_eq!((view.util_status, view.device, view.util_samples), (VALID, 55, 1));
        }
    }
    let reader = fixture([active; 2], false, &[0x13]);
    reader.0.state.lock().as_ref().unwrap().session.shared.sleep_epoch.store(1, Ordering::Release);
    assert_ne!(reader.read().util_status, VALID);
    let gated = fixture([Ok(None); 2], true, &[]).read();
    assert_eq!((gated.util_status, gated.device), (VALID, 0));
    assert_ne!(fixture([Err(()); 2], true, &[]).read().util_status, VALID);
    for i in 0..3 {
        for first in [active, Err(()), Ok(Some(0))] {
            let mut batch = [0x13; 3];
            batch[i] = 0x16;
            let reader = fixture([first, active], false, &batch);
            let view = reader.read();
            assert_eq!(view.pstate_status, UNAVAILABLE);
            assert_ne!(view.util_status, VALID);
            let state = reader.0.state.lock();
            let fw = state.as_ref().unwrap();
            assert_eq!(fw.events.recovery_statistics, 1);
            assert_eq!(fw.channels.state.read.get(), 3);
            assert_eq!(fw.session.reads.get(), 1);
        }
    }
    for flag in [0, 1, 2] {
        let reader = fixture([active; 2], false, &[0x13]);
        [&reader.0.crashed, &reader.0.sleeping, &reader.0.orphaned][flag].store(true, Ordering::Release);
        assert_eq!(reader.read().pstate_status, UNAVAILABLE);
        let state = reader.0.state.lock();
        assert_eq!(state.as_ref().unwrap().session.reads.get(), 0);
    }
    for quarantine in [false, true] {
        let reader = fixture([active; 2], false, &[0x13]);
        let mut state = reader.0.state.lock();
        let fw = state.as_mut().unwrap();
        if quarantine { fw.events.stats_quarantined = true; } else { fw.channels.records.clear(); }
        drop(state);
        assert_eq!(reader.read().pstate_status, UNAVAILABLE);
    }
}
"""
    reader_test = ("mod event { #[derive(Clone, Copy)] " +
                   extract_block(event, "pub(super) enum PowerObservation") +
                   " } use event::PowerObservation;\n" + reader_test)
    methods = "\n".join(extract_block(event, "fn " + name + "(") for name in (
        "invalidate_statistics", "statistics_suspended", "observe_statistics_power",
        "read_statistics", "drain_statistics"))
    reader_test = (reader_test.replace("@METHODS@", methods)
                   .replace("@ACTIVITY@", activity)
                   .replace("@OBSERVE@", extract_block(driver, "pub(crate) fn observe_statistics_power"))
                   .replace("@NEW_RECOVERY@", extract_block(recovery, "fn new_recovery"))
                   .replace("@READ@", extract_block(g16_stats_text, "pub(crate) fn read("))
                   .replace("@READ_FIRMWARE@", read_firmware))
    rust_src = f"""
#![allow(dead_code)]
#[path = "{telemetry_path}"]
mod telemetry;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
{state_freqs_struct}

{state_freqs_impl}

{reports_pstate_fn}

{qualify_fn}

use telemetry::{{Protocol, Readout, VALID, UNAVAILABLE}};
{qualify_state}
{reader_test}

fn main() {{
    check_activity();
    check_reader();
    // Structural safety invariants verified on real production source.
    assert!({str(has_register_qualified).lower()}, "probe_g16 must call sysfs_exports::register_qualified");
    assert!({str(has_sleep_guard).lower()}, "g16::stats::Reader::read_firmware must guard sleeping before MMIO/ring reads");
    assert!({str(has_handoff_guard).lower()}, "g16::boot::Session::observed_pstate must use while_powered PPL handoff guard");

    // T8132 (M4 / J773g) 11-row DVFS table: S0=0 (off), S1=338 .. S10=1578 MHz.
    let j773g_mhz: [u32; 11] = [0, 338, 492, 618, 796, 956, 1080, 1212, 1344, 1470, 1578];
    let freqs = StateFrequencies::new(j773g_mhz.iter().copied()).expect("11 states fit in StateFrequencies");
    assert_eq!(freqs.max_pstate(), 10);
    assert_eq!(freqs.hz(0), None);
    assert_eq!(freqs.hz(1), Some(338_000_000));
    assert_eq!(freqs.hz(10), Some(1_578_000_000));
    assert_eq!(freqs.hz(11), None);
    assert_eq!(freqs.max_hz(), Some(1_578_000_000));

    let proto = {t8132_protocol};
    assert!(proto.reports_pstate(), "T8132 telemetry_protocol must report pstate");

    const AGE: u64 = 16_000_000;
    let mut t = telemetry::Telemetry::new(proto, freqs.max_pstate());

    // Two 8 ms utilisation windows (192000 ticks @ 24 MHz) at 50% device utilisation.
    let mut u0 = [0u32; 18];
    u0[0] = 0x13;
    u0[1] = 1_000_000;
    u0[3] = 20;
    u0[4] = 40;
    u0[6] = 50;
    t.record(&u0, 1000, AGE);

    let mut u1 = u0;
    u1[1] += 192_000;
    t.record(&u1, 9_000_000, AGE);

    // Performance state interval (0x19) + report (0x1b) at S10 (1578 MHz).
    let mut interval = [0u32; 18];
    interval[0] = 0x19;
    interval[1] = 1_192_000;
    t.record(&interval, 9_000_000, AGE);

    let mut state = [0u32; 18];
    state[0] = 0x1b;
    state[1] = 10;
    state[3] = 10;
    t.record(&state, 9_000_000, AGE);

    let mut view = qualify(proto, t.read(9_000_000, AGE));
    assert_eq!(view.util_status, telemetry::VALID);
    assert_eq!((view.tiler, view.renderer, view.device), (20, 40, 50));
    assert_eq!(view.pstate_status, telemetry::VALID);
    assert_eq!(view.pstate, 10);
    assert_eq!(view.busy_status, telemetry::VALID);
    assert_eq!(view.busy_ns, 4_000_000);
    view.achieved_frequency_hz = freqs.hz(view.pstate).unwrap_or(0);
    assert_eq!(view.achieved_frequency_hz, 1_578_000_000);

    // Out-of-range pstate (11 > max_pstate 10) must be rejected.
    state[1] = 11;
    state[3] = 11;
    t.record(&state, 9_500_000, AGE);
    assert_eq!(qualify(proto, t.read(9_500_000, AGE)).pstate_status, telemetry::UNAVAILABLE);

    // Restore a valid pstate before testing idle gate and suspend invalidation.
    state[1] = 10;
    state[3] = 10;
    t.record(&state, 9_600_000, AGE);
    assert_eq!(qualify(proto, t.read(9_600_000, AGE)).pstate_status, telemetry::VALID);

    // Idle power-gating reads valid idle (0%) and off (state 0 -> 0 Hz) once last sample ages out.
    t.gate();
    let gated = qualify(proto, t.read(9_600_000 + AGE, AGE));
    assert_eq!(gated.util_status, telemetry::VALID);
    assert_eq!((gated.tiler, gated.renderer, gated.device), (0, 0, 0));
    assert_eq!((gated.pstate_status, gated.pstate), (telemetry::VALID, 0));

    // Suspend/sleep boundary invalidates both utilisation and pstate (never reads idle).
    t.invalidate();
    let invalidated = qualify(proto, t.read(9_600_000 + AGE + 1, AGE));
    assert_eq!(invalidated.util_status, telemetry::STALE);
    assert_eq!(invalidated.pstate_status, telemetry::STALE);

    // T6030 (M3 Pro / J516s) 9-row firmware DVFS table (NINE_ROW_LAYOUT): S0=0 (off), S1=338 .. S8=1380 MHz.
    assert!({str(t6030_powered_none).lower()}, "t6030::LAYOUT.powered must be None on G15S 26B123");
    let j516s_mhz: [u32; 9] = [0, 338, 618, 796, 924, 1056, 1182, 1312, 1380];
    let t6030_freqs = StateFrequencies::new(j516s_mhz.iter().copied()).expect("9 states fit in StateFrequencies");
    assert_eq!(t6030_freqs.max_pstate(), 8);
    assert_eq!(t6030_freqs.hz(0), None);
    assert_eq!(t6030_freqs.hz(1), Some(338_000_000));
    assert_eq!(t6030_freqs.hz(8), Some(1_380_000_000));
    assert_eq!(t6030_freqs.hz(9), None);
    assert_eq!(t6030_freqs.max_hz(), Some(1_380_000_000));

    let t6030_proto = {t6030_protocol};
    assert!(t6030_proto.reports_pstate(), "T6030 telemetry_protocol must report pstate");
    let mut t6030_tel = telemetry::Telemetry::new(t6030_proto, t6030_freqs.max_pstate());
    t6030_tel.record(&u0, 1000, AGE);
    t6030_tel.record(&u1, 9_000_000, AGE);
    t6030_tel.record(&interval, 9_000_000, AGE);
    let mut t6030_state = [0u32; 18];
    t6030_state[0] = 0x1b;
    t6030_state[1] = 8;
    t6030_state[3] = 8;
    t6030_tel.record(&t6030_state, 9_000_000, AGE);
    let mut t6030_view = qualify(t6030_proto, t6030_tel.read(9_000_000, AGE));
    assert_eq!(t6030_view.pstate_status, telemetry::VALID);
    assert_eq!(t6030_view.pstate, 8);
    t6030_view.achieved_frequency_hz = t6030_freqs.hz(t6030_view.pstate).unwrap_or(0);
    assert_eq!(t6030_view.achieved_frequency_hz, 1_380_000_000);
    t6030_state[1] = 9;
    t6030_state[3] = 9;
    t6030_tel.record(&t6030_state, 9_500_000, AGE);
    assert_eq!(qualify(t6030_proto, t6030_tel.read(9_500_000, AGE)).pstate_status, telemetry::UNAVAILABLE);

    // The ring decoder alone cannot recover pstate without a firmware protocol.
    let none = telemetry::Telemetry::new(telemetry::Protocol::NONE, 10);
    let none_view = qualify(telemetry::Protocol::NONE, none.read(0, AGE));
    assert_eq!(none_view.pstate_status, telemetry::UNSUPPORTED);
    assert_eq!(none_view.busy_status, telemetry::UNSUPPORTED);

    // A guarded state observation can supply a clock independently of ring capabilities.
    let actual = qualify_state(Protocol::NONE, none_view, false, Some(8), 42);
    assert_eq!((actual.pstate_status, actual.pstate, actual.pstate_host_ns), (VALID, 8, 42));
    assert_eq!(actual.busy_status, telemetry::UNSUPPORTED);
    assert_eq!(t6030_freqs.hz(actual.pstate), Some(1_380_000_000));
    for missing in [None, Some(0)] {{
        let view = qualify_state(Protocol::NONE, actual, false, missing, 43);
        assert_eq!((view.pstate_status, view.pstate, view.pstate_host_ns), (UNAVAILABLE, 0, 0));
    }}
    assert_eq!(qualify_state(Protocol::NONE, none_view, true, Some(8), 44), none_view);
    assert_eq!(qualify_state(proto, gated, false, Some(8), 45), gated);
    assert_eq!(qualify_state(proto, invalidated, true, Some(8), 46), invalidated);

    println!("ok: g16 qualified telemetry tests passed");
}}
"""

    with tempfile.TemporaryDirectory() as td:
        src = Path(td) / "test.rs"
        exe = Path(td) / "test"
        src.write_text(rust_src)
        subprocess.run(["rustc", "--edition=2021", str(src), "-o", str(exe)], check=True)
        run = subprocess.run([str(exe)])
        return run.returncode


if __name__ == "__main__":
    sys.exit(main())
