// SPDX-License-Identifier: GPL-2.0-only OR MIT

//! System sleep: the firmware goes idle, its domain goes off, and it restarts warm.
//!
//! The firmware isn't initialized again. It keeps its rings and state in DRAM, so a restart is
//! the RTKit handshake. That only works after a real wake: iBoot's last wake program reprograms
//! the GPU's tables with the domain on and leaves it off, and after a stop with no sleep the
//! firmware doesn't answer the handshake.
//!
//! So `.prepare` only drains and closes publication, and the stop is left to the sleep's commit,
//! which runs it with interrupts off and every refusal behind it. A sleep refused before then
//! finds the firmware never stopped. The order is G17's, which macOS's power words on T8132
//! agree with. The configured stop determines when the PMP vote is withdrawn.
//!
//! Only a real wake restarts the firmware. A sleep refused after a stop leaves it stopped and
//! publication closed until the next real sleep, with the domain on.
//!
//! G15S snapshots SRAM and withdraws its PMP request in `.prepare`, while the provider can
//! acknowledge. The quiet commit idles firmware. A canceled registration discards the snapshot
//! and reasserts the running request. A real wake restores SRAM before RUN.

#[cfg(not(test))]
use core::sync::atomic::Ordering;

#[cfg(not(test))]
use kernel::{
    bindings,
    prelude::*,
    sync::Arc,
    time::{delay::fsleep, Delta},
    workqueue::{DelayedWork, Work},
};

#[cfg(not(test))]
use super::{
    hw::{SleepSram, SleepStop},
    recovery::now_ns,
    regs::{self, ASC_RUN},
    Firmware, Gpu, Shared,
};
#[cfg(not(test))]
use crate::driver::{AsahiPlatformDriverData, SleepOps};

#[cfg(test)]
type Result<T = ()> = core::result::Result<T, i32>;
#[cfg(test)]
const EBUSY: i32 = -16;
#[cfg(test)]
const ENODATA: i32 = -61;

fn prepare(qualified: bool, down: impl FnOnce() -> Result) -> Result {
    if !qualified {
        return Err(EBUSY);
    }
    down()
}

#[derive(Debug, PartialEq)]
enum Wake {
    Abort,
    Dark,
    Hold,
    Restart(bool),
}

fn completion(stopped: Option<bool>, real: bool, dark: bool, was_dark: bool, held: bool) -> Wake {
    if !real && !was_dark {
        return if stopped == Some(false) {
            Wake::Abort
        } else {
            Wake::Hold
        };
    }
    if dark {
        return Wake::Dark;
    }
    Wake::Restart(was_dark || stopped == Some(true) || (stopped.is_none() && held))
}

#[derive(Clone, Copy, PartialEq)]
enum Sram {
    Unused,
    BestEffort,
    Required,
}

impl Sram {
    fn for_profile(chip: u32, described: bool) -> Self {
        match (chip, described) {
            (_, false) => Self::Unused,
            // G15S was qualified with a warning on write-back failure.
            (0x6030, true) => Self::BestEffort,
            (_, true) => Self::Required,
        }
    }
}

fn restart(
    sram: Sram,
    saved: bool,
    restore: impl FnOnce() -> Result,
    run: impl FnOnce() -> Result,
) -> Result {
    match (sram, saved) {
        (Sram::Required, false) => return Err(ENODATA),
        (Sram::Required, true) => restore()?,
        (Sram::BestEffort, true) => {
            let _ = restore();
        }
        _ => {}
    }
    run()
}

/// Time work in flight gets to finish before the sleep is refused.
#[cfg(not(test))]
const DRAIN_NS: u64 = 3_000_000_000;
#[cfg(not(test))]
const DRAIN_TICK_MS: i64 = 2;

#[cfg(not(test))]
extern "C" {
    fn asahi_g16_tvm_enable(dev: *mut core::ffi::c_void) -> core::ffi::c_int;
    fn asahi_g16_commit_prepare_ex(
        dev: *mut core::ffi::c_void,
        rtk: *mut bindings::apple_rtkit,
        quiet: bool,
        sram_offset: u64,
        save_len: usize,
        restore_len: usize,
    ) -> *mut core::ffi::c_void;
    fn asahi_g16_stop_now(
        dev: *mut core::ffi::c_void,
        rtk: *mut bindings::apple_rtkit,
        sram_offset: u64,
        save_len: usize,
        restore_len: usize,
    ) -> *mut core::ffi::c_void;
    fn asahi_g16_sram_restore() -> core::ffi::c_int;
    fn asahi_g17_pmp_request(dev: *mut core::ffi::c_void, enable: bool) -> core::ffi::c_int;
    fn apple_rtkit_resume_rx(rtk: *mut bindings::apple_rtkit);
    fn asahi_g17_commit_finish(commit: *mut core::ffi::c_void, saved: *mut u32) -> bool;
    fn asahi_g17_power_auto_off(dev: *mut core::ffi::c_void, saved: *mut u32) -> core::ffi::c_int;
    fn asahi_g17_power_lower(dev: *mut core::ffi::c_void) -> core::ffi::c_int;
    fn asahi_g17_power_raise(dev: *mut core::ffi::c_void, saved: u32) -> core::ffi::c_int;
    fn asahi_g17_power_auto_on(dev: *mut core::ffi::c_void, saved: u32) -> core::ffi::c_int;
    fn asahi_g16_register_pm_notify(
        dev: *mut core::ffi::c_void,
        post_suspend: unsafe extern "C" fn(*mut bindings::device),
    ) -> core::ffi::c_int;
    fn asahi_sleep_pd_suspend_noirq_hold(
        dev: *mut core::ffi::c_void,
        hold_firmware: bool,
    ) -> core::ffi::c_int;
}

#[cfg(not(test))]
impl Firmware {
    /// Nothing published, nothing waiting and no recovery under way.
    fn sleep_quiet(&mut self) -> Result<bool> {
        self.drain_rings()?;
        Ok(self.engine.flights.is_empty()
            && self.engine.pending.is_empty()
            && !self.engine.frozen
            && !self.slots.scrubbing_active()
            && self.recovery_idle()?)
    }

    /// The run bit and the RTKit handshake, with the firmware's state as it was left. `held`:
    /// the stop masked the mailbox's receive interrupt, which comes back with the receive path.
    fn sleep_restart(&mut self, held: bool) -> Result {
        // Start the next render on each pass slot fresh after the firmware restarts, and the
        // next compute of every UMA manager left bound from a reloaded record.
        self.pools.invalidate();
        self.slots.restart_compute_uma();
        self.session.rtkit.warm_restart()?;
        if held {
            // SAFETY: The RTKit handle lasts until reboot; the stop masked the interrupt once.
            unsafe { apple_rtkit_resume_rx(self.session.rtkit.as_raw()) };
        }
        let control = self.session.regs.asc_control()?;
        if held {
            dev_info!(
                self.session.dev.as_ref(),
                "GPU firmware restart: ASC control {:#x} with GFX back on\n",
                control
            );
        }
        self.session.regs.set_asc_control(control | ASC_RUN)?;
        regs::mb();
        self.session.rtkit.boot()?;
        if self.session.idle_power_off() {
            match super::channel::devctl_submit(
                &mut self.session,
                &mut self.channels,
                &mut self.events,
                &self.init,
                &super::fw::channels::DevCtl::idle_power_off(true),
                true,
            ) {
                Ok(()) | Err(EAGAIN) => {}
                Err(error) => {
                    dev_warn!(
                        self.session.dev.as_ref(),
                        "G16: post-sleep idle_power_off re-arm failed: {:?}\n",
                        error
                    );
                }
            }
        }
        Ok(())
    }
}

#[cfg(not(test))]
impl Shared {
    /// The PMP's request for the GPU, where the device tree names one. The PMP may use a device
    /// whose request is set, so it's only ever set with the domain on.
    pub(crate) fn pmp_request(&self, enable: bool) {
        let _ = self.set_pmp_request(enable);
    }

    fn set_pmp_request(&self, enable: bool) -> Result {
        // SAFETY: `dev` is the live GPU device.
        let ret = unsafe { asahi_g17_pmp_request(self.dev.as_raw().cast(), enable) };
        if ret != 0 {
            dev_warn!(
                self.dev.as_ref(),
                "PMP request for the GPU, {}: {}\n",
                if enable { "on" } else { "off" },
                ret
            );
        }
        kernel::error::to_result(ret)
    }

    fn lower_domain(&self) {
        // Before the domain goes: the PMP reads the GPU's counters while its request is set.
        self.pmp_request(false);
        let mut saved = 0;
        // SAFETY: `dev` is the live GPU device and `saved` is writable.
        let ret = unsafe { asahi_g17_power_auto_off(self.dev.as_raw().cast(), &mut saved) };
        if ret != 0 {
            dev_warn!(self.dev.as_ref(), "GPU domain, automatic off: {}\n", ret);
        }
        self.sleep_ps.store(saved, Ordering::Relaxed);
        // SAFETY: `dev` is the live GPU device.
        let ret = unsafe { asahi_g17_power_lower(self.dev.as_raw().cast()) };
        if ret != 0 {
            dev_warn!(self.dev.as_ref(), "GPU domain slow to go off: {}\n", ret);
        }
    }

    fn raise_domain(&self) -> Result {
        let saved = self.sleep_ps.load(Ordering::Relaxed);
        // SAFETY: `dev` is the live GPU device.
        kernel::error::to_result(unsafe { asahi_g16_tvm_enable(self.dev.as_raw().cast()) })?;
        // SAFETY: `dev` is the live GPU device.
        kernel::error::to_result(unsafe {
            asahi_g17_power_raise(self.dev.as_raw().cast(), saved)
        })?;
        // SAFETY: `dev` is the live GPU device.
        kernel::error::to_result(unsafe {
            asahi_g17_power_auto_on(self.dev.as_raw().cast(), saved)
        })
    }

    /// With the sleeping flag set, joins whatever may be reading the firmware's registers.
    fn join_workers(self: &Arc<Self>) {
        // Dropping the handle cancels an expiry that's still pending.
        self.cancel_resnap();
        // SAFETY: An initialized, pinned delayed work of this Shared. A pending callback owned
        // one Arc that it can no longer reclaim. Later enqueues run into the sleeping check.
        let cancelled = unsafe {
            let work = Work::raw_get(DelayedWork::raw_as_work(&self.poll));
            let delayed = kernel::container_of!(work, bindings::delayed_work, work);
            bindings::cancel_delayed_work_sync(delayed)
        };
        if cancelled {
            // SAFETY: See above.
            drop(unsafe { Arc::from_raw(Arc::as_ptr(self)) });
        }
        // SAFETY: Same contract for the idle UMA shrink delayed work of this Shared.
        let shrink_cancelled = unsafe {
            let work = Work::raw_get(DelayedWork::raw_as_work(&self.uma_shrink));
            let delayed = kernel::container_of!(work, bindings::delayed_work, work);
            bindings::cancel_delayed_work_sync(delayed)
        };
        if shrink_cancelled {
            // SAFETY: See above.
            drop(unsafe { Arc::from_raw(Arc::as_ptr(self)) });
        }
        self.events.drain();
        self.events_unbound.drain();
        // `sleeping` is already set, so draining queued scrubs under `scrub_queue`
        // guarantees no concurrent `enqueue_scrubs()` can still queue onto `scrub_wq`
        // while `scrub_wq.drain()` runs. Drop each drained item outside the spinlock.
        loop {
            let item = self.scrub_queue.lock().pop();
            let Some(item) = item else {
                break;
            };
            drop(item);
        }
        self.scrub_wq.drain();
        self.grow_wq.drain();
        self.feed.pause();
        self.feed_wq.drain();
        self.feed.release_floor();
    }

    /// Waits for what's been published to retire. The poll work keeps running meanwhile.
    fn wait_quiet(self: &Arc<Self>, deadline: u64) -> Result {
        loop {
            self.check()?;
            let now = now_ns();
            {
                let mut state = self.state.lock();
                let firmware = state.as_deref_mut().ok_or(ENODEV)?;
                if firmware.sleep_quiet()? {
                    return Ok(());
                }
            }
            if now >= deadline {
                return Err(EBUSY);
            }
            self.poll_now();
            fsleep(Delta::from_millis(DRAIN_TICK_MS));
        }
    }

    /// Leaves the stop to the sleep's commit, or with [`SleepStop::Prepare`] stops the firmware
    /// now. False, with the reason logged, if neither can be.
    fn leave_for_commit(
        &self,
        firmware: &mut Firmware,
        stop: SleepStop,
        quiet: bool,
        sram: Option<SleepSram>,
    ) -> bool {
        let dev = self.dev.as_raw().cast();
        let rtk = firmware.session.rtkit.as_raw();
        let (start, save, restore) =
            sram.map_or((0, 0, 0), |r| (r.start as u64, r.save, r.restore));
        // SAFETY: `dev` and RTKit stay live, and `.complete` releases the registration.
        let commit = unsafe {
            match stop {
                SleepStop::Commit => {
                    asahi_g16_commit_prepare_ex(dev, rtk, quiet, start, save, restore)
                }
                SleepStop::Prepare => asahi_g16_stop_now(dev, rtk, start, save, restore),
            }
        };
        match kernel::error::from_err_ptr(commit) {
            Ok(commit) => {
                self.sleep_commit.store(commit, Ordering::Release);
                true
            }
            Err(error) => {
                dev_warn!(
                    self.dev.as_ref(),
                    "no GPU stop for the sleep ({:?}): refusing the sleep\n",
                    error
                );
                false
            }
        }
    }

    /// Whether the commit stopped the firmware, if the stop was left to it.
    fn sleep_commit_finish(&self) -> Option<bool> {
        let commit = self
            .sleep_commit
            .swap(core::ptr::null_mut(), Ordering::AcqRel);
        if commit.is_null() {
            return None;
        }
        let mut saved = self.sleep_ps.load(Ordering::Relaxed);
        // SAFETY: `commit` came from prepare or stop_now and is finished only once.
        let stopped = unsafe { asahi_g17_commit_finish(commit, &mut saved) };
        self.sleep_ps.store(saved, Ordering::Relaxed);
        Some(stopped)
    }

    /// Waits for quiet, closes publication and leaves the stop to the commit. Refuses if the
    /// commit can't take it: a stop here loses the GPU after a refused sleep. A refusal
    /// changes nothing.
    fn sleep_down(
        self: &Arc<Self>,
        stop: SleepStop,
        quiet: bool,
        sram: Option<SleepSram>,
    ) -> Result {
        // The commit's G15S stop: the PMP's request goes in `.prepare`. The stop in `.prepare`
        // withdraws it itself, after the run bit, as macOS does.
        let early = quiet && stop == SleepStop::Commit;
        if self.sleep_dark_held.load(Ordering::Acquire) {
            // Still parked from a dark wake: firmware is stopped, SRAM is saved and
            // `sleep_ps` holds the awake word. Keep GFX off without overwriting it.
            // SAFETY: `dev` is the live GPU device.
            let ret = unsafe { asahi_g17_power_lower(self.dev.as_raw().cast()) };
            if ret != 0 {
                dev_warn!(self.dev.as_ref(), "GPU domain slow to go off: {}\n", ret);
            }
            return Ok(());
        }
        if self.sleeping.load(Ordering::Acquire) {
            // After a sleep refused past the stop, only the domain is left to lower.
            self.lower_domain();
            return Ok(());
        }
        if self.crashed.load(Ordering::Acquire) {
            // Nothing to save: the domain only has to be off for the sleep.
            self.sleeping.store(true, Ordering::Release);
            self.join_workers();
            self.lower_domain();
            return Ok(());
        }
        self.wait_quiet(now_ns().saturating_add(DRAIN_NS))?;
        self.sleeping.store(true, Ordering::Release);
        self.join_workers();
        let left = {
            let mut state = self.state.lock();
            match state.as_deref_mut() {
                Some(firmware) => firmware
                    .sleep_quiet()
                    .and_then(|quiet| if quiet { Ok(()) } else { Err(EBUSY) })
                    .and_then(|_| {
                        // G15S: the PMP's request goes now, with the work drained, as macOS
                        // withdraws it at its GPU stop 4.4 s before the commit: at the commit
                        // the PMP is in its own sleep steps and its acknowledgment doesn't come
                        // (J516s: the commit's withdrawal failed, PMU +4 0xfe).
                        if self.leave_for_commit(firmware, stop, quiet, sram) {
                            if early {
                                if let Err(error) = self.set_pmp_request(false) {
                                    let _ = self.sleep_commit_finish();
                                    self.pmp_request(true);
                                    return Err(error);
                                }
                            }
                            firmware.power.release_clpc_now();
                            firmware.events.invalidate_statistics();
                            self.active_flights.store(0, Ordering::Release);
                            Ok(())
                        } else {
                            Err(EBUSY)
                        }
                    }),
                None => Err(ENODEV),
            }
        };
        match left {
            Ok(()) => Ok(()),
            Err(error) => {
                self.feed.resume();
                self.sleeping.store(false, Ordering::Release);
                self.poll_now();
                Err(error)
            }
        }
    }

    /// Keeps the firmware stopped after a sleep that never reached the hardware. False if
    /// there's no domain to keep it in.
    fn sleep_hold(self: &Arc<Self>) -> bool {
        if self.crashed.load(Ordering::Acquire) || self.raise_domain().is_err() {
            return false;
        }
        dev_warn!(
            self.dev.as_ref(),
            "sleep refused: GPU firmware stays stopped until a real sleep\n"
        );
        true
    }

    /// Raises the domain and restarts the firmware. A failure loses the device. `held`: the
    /// stop was made in `.prepare`, with the mailbox's receive interrupt masked.
    fn sleep_up(self: &Arc<Self>, held: bool, sram: Sram, saved: bool) -> Result {
        let started = now_ns();
        let result = {
            let mut state = self.state.lock();
            match state.as_deref_mut() {
                Some(firmware) if !self.crashed.load(Ordering::Acquire) => {
                    self.raise_domain().and_then(|_| {
                        // As macOS: the request once the domain is on, before the firmware's
                        // mailbox and handshake.
                        self.pmp_request(true);
                        restart(
                            sram,
                            saved,
                            || {
                                // SAFETY: Writes back what the stop saved, with GFX on.
                                let ret = unsafe { asahi_g16_sram_restore() };
                                if ret != 0 {
                                    dev_warn!(
                                        self.dev.as_ref(),
                                        "GPU SRAM not written back: {}\n",
                                        ret
                                    );
                                }
                                kernel::error::to_result(ret)
                            },
                            || firmware.sleep_restart(held),
                        )
                        .map(|()| firmware.events.invalidate_statistics())
                    })
                }
                _ if sram == Sram::Required => self.raise_domain().and(Err(ENODEV)),
                _ => self.raise_domain(),
            }
        };
        self.sleep_epoch.fetch_add(1, Ordering::AcqRel);
        // Latch a failed restart before submitters can observe the end of sleep.
        if let Err(error) = result {
            self.fail_stop(error);
        }
        self.sleeping.store(false, Ordering::Release);
        match result {
            Ok(()) => {
                dev_info!(
                    self.dev.as_ref(),
                    "GPU firmware back in {} us\n",
                    now_ns().saturating_sub(started) / 1000
                );
                self.feed.resume();
                self.poll_now();
                Ok(())
            }
            Err(error) => {
                dev_err!(
                    self.dev.as_ref(),
                    "GPU firmware did not come back: {:?}\n",
                    error
                );
                Err(error)
            }
        }
    }
}

#[cfg(not(test))]
impl Gpu {
    /// Called before any device suspends. Only a sleep that powers the SoC down gets here.
    fn sleep_prepare(&self) -> Result {
        prepare(self.cfg.deep_sleep, || {
            let result = self.shared.sleep_down(
                self.cfg.sleep_stop,
                self.cfg.sleep_quiet_stop,
                self.cfg.sleep_sram,
            );
            if let Err(error) = result {
                dev_warn!(self.shared.dev.as_ref(), "GPU refused sleep: {:?}\n", error);
            }
            result
        })
    }

    fn sleep_sram(&self) -> Sram {
        Sram::for_profile(self.cfg.chip_id, self.cfg.sleep_sram.is_some())
    }

    /// Called after every device resumed, whether or not the sleep reached the hardware.
    fn sleep_complete(&self) {
        if !self.shared.sleeping.load(Ordering::Acquire) {
            return;
        }
        // SAFETY: Reads global flag words.
        let real = unsafe { bindings::pm_resume_via_firmware() };
        // SAFETY: Reads global flag words.
        let dark = unsafe { bindings::pm_dark_wake() };
        let stopped = self.shared.sleep_commit_finish();
        let held = self.cfg.sleep_stop == SleepStop::Prepare;
        let was_dark = self.shared.sleep_dark_held.load(Ordering::Acquire);
        let wake = completion(stopped, real, dark, was_dark, held);
        if wake == Wake::Abort {
            dev_info!(
                self.shared.dev.as_ref(),
                "sleep refused before the commit: GPU firmware never stopped\n"
            );
            if self.cfg.sleep_quiet_stop {
                self.shared.pmp_request(true);
            }
            self.shared.feed.resume();
            self.shared.sleeping.store(false, Ordering::Release);
            self.shared.poll_now();
            return;
        }
        if wake == Wake::Dark {
            self.shared.sleep_dark_held.store(true, Ordering::Release);
            dev_info!(
                self.shared.dev.as_ref(),
                "dark wake: GPU firmware stays stopped\n"
            );
            return;
        }
        self.shared.sleep_dark_held.store(false, Ordering::Release);
        if wake == Wake::Hold && self.shared.sleep_hold() {
            return;
        }
        let saved = wake == Wake::Restart(true);
        let _ = self.shared.sleep_up(held, self.sleep_sram(), saved);
    }

    /// Runs at `PM_POST_SUSPEND` if a dark-wake re-entry failed before `.prepare` reached us.
    fn sleep_dark_finish(&self) {
        // SAFETY: Reads a global flag word.
        if !self.shared.sleep_dark_held.load(Ordering::Acquire)
            || unsafe { bindings::pm_dark_wake() }
        {
            return;
        }
        self.shared.sleep_dark_held.store(false, Ordering::Release);
        let held = self.cfg.sleep_stop == SleepStop::Prepare;
        dev_info!(
            self.shared.dev.as_ref(),
            "dark wake over without a resume: restarting GPU firmware\n"
        );
        let _ = self.shared.sleep_up(held, self.sleep_sram(), true);
    }
}

/// g16 has not opted into hibernation-restore containment; it keeps its
/// current behaviour via the no-op default.
#[cfg(not(test))]
impl crate::gpu::HibRestoreContain for Gpu {}

/// # Safety
///
/// `dev` must be a device this driver is bound to, as for a PM core callback.
#[cfg(not(test))]
unsafe fn sleep_gpu<'a>(dev: *mut bindings::device) -> Option<&'a Arc<Gpu>> {
    // SAFETY: Probe stored a `Pin<KBox<Option<AsahiPlatformDriverData>>>` here, and the PM core
    // keeps the device bound for the duration of a callback.
    let data =
        unsafe { &*bindings::dev_get_drvdata(dev).cast::<Option<AsahiPlatformDriverData<'a>>>() };
    data.as_ref()?.g16.as_ref()
}

/// Runs before any device suspends, so the GPU goes first and work still in flight can finish.
#[cfg(not(test))]
unsafe extern "C" fn sleep_prepare(dev: *mut bindings::device) -> core::ffi::c_int {
    // SAFETY: Reads a global flag word.
    if !unsafe { bindings::pm_suspend_via_firmware() } {
        return 0;
    }
    // SAFETY: Called by the PM core.
    match unsafe { sleep_gpu(dev) } {
        Some(gpu) => kernel::error::from_result(|| gpu.sleep_prepare().map(|_| 0)),
        None => EBUSY.to_errno(),
    }
}

/// Runs after every device resumed. Does nothing unless [`sleep_prepare`] closed publication.
#[cfg(not(test))]
unsafe extern "C" fn sleep_complete(dev: *mut bindings::device) {
    // SAFETY: Called by the PM core.
    if let Some(gpu) = unsafe { sleep_gpu(dev) } {
        gpu.sleep_complete();
    }
}

/// Holds the GPU's attached power domain across `suspend_noirq` whenever firmware stays live
/// past `suspend_noirq` (always in s2idle, and in firmware-driven sleep while a commit-time stop
/// is armed).
#[cfg(not(test))]
unsafe extern "C" fn sleep_suspend_noirq(dev: *mut bindings::device) -> core::ffi::c_int {
    // SAFETY: Called by the PM core with a bound GPU device.
    let hold_firmware = unsafe { sleep_gpu(dev) }.is_some_and(|gpu| {
        gpu.cfg.sleep_stop == SleepStop::Commit
            && !gpu.shared.sleep_commit.load(Ordering::Acquire).is_null()
    });
    // SAFETY: `dev` is a bound GPU device with sleep_pd initialized at probe.
    unsafe { asahi_sleep_pd_suspend_noirq_hold(dev.cast(), hold_firmware) }
}

#[cfg(not(test))]
static SLEEP_OPS: SleepOps = SleepOps(bindings::dev_pm_ops {
    prepare: Some(sleep_prepare),
    complete: Some(sleep_complete),
    suspend_noirq: Some(sleep_suspend_noirq),
    resume_noirq: Some(crate::driver::sleep_resume_noirq),
    // SAFETY: All-zero is the absence of every other callback.
    ..unsafe { core::mem::zeroed() }
});

#[cfg(not(test))]
unsafe extern "C" fn sleep_post_suspend(dev: *mut bindings::device) {
    // SAFETY: Called by the PM notifier while `dev` is bound.
    if let Some(gpu) = unsafe { sleep_gpu(dev) } {
        gpu.sleep_dark_finish();
    }
}

#[cfg(not(test))]
pub(super) fn register_pm_notify(shared: &Shared) -> Result {
    // SAFETY: `dev` is the live GPU device; devm unregisters on unbind.
    kernel::error::to_result(unsafe {
        asahi_g16_register_pm_notify(shared.dev.as_raw().cast(), sleep_post_suspend)
    })
}

/// The G16 driver's sleep callbacks.
#[cfg(not(test))]
pub(super) fn ops() -> &'static bindings::dev_pm_ops {
    &SLEEP_OPS.0
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn g15c_refuses_before_sleep_down() {
        let cfg = include_str!("hw.rs")
            .split_once("mod t6031 {")
            .unwrap()
            .1
            .split_once("const CONFIG: Config = Config {")
            .unwrap()
            .1
            .split_once("};")
            .unwrap()
            .0;
        assert!(cfg.contains("deep_sleep: false,"));
        assert!(cfg.contains("sleep_sram: None,"));
        let (mut feed, mut domain, mut sram, mut token) = (0, 0, 0, 0);
        let result = prepare(cfg.contains("deep_sleep: true,"), || {
            feed += 1;
            domain += 1;
            sram += 1;
            token += 1;
            Ok(())
        });
        assert_eq!(result, Err(-16));
        assert_eq!((feed, domain, sram, token), (0, 0, 0, 0));
    }

    #[test]
    fn drain_timeout_is_a_veto() {
        assert_eq!(prepare(true, || Err(EBUSY)), Err(EBUSY));
    }

    #[test]
    fn abort_and_stop_are_distinct() {
        assert_eq!(
            completion(Some(false), false, false, false, false),
            Wake::Abort
        );
        assert_eq!(
            completion(Some(true), false, false, false, false),
            Wake::Hold
        );
        assert_eq!(
            completion(Some(true), true, false, false, false),
            Wake::Restart(true)
        );
        assert_eq!(
            completion(None, true, false, false, false),
            Wake::Restart(false)
        );
        assert_eq!(
            completion(None, true, false, false, true),
            Wake::Restart(true)
        );
    }

    #[test]
    fn dark_reentry_keeps_the_original_save() {
        assert_eq!(completion(Some(true), true, true, false, true), Wake::Dark);
        assert_eq!(completion(None, false, true, true, true), Wake::Dark);
        assert_eq!(
            completion(None, false, false, true, true),
            Wake::Restart(true)
        );
    }

    #[test]
    fn required_sram_precedes_run() {
        let required = Sram::for_profile(0xffff, true);
        assert_eq!(
            restart(required, false, || unreachable!(), || panic!("RUN")),
            Err(ENODATA)
        );
        assert_eq!(
            restart(required, true, || Err(-5), || panic!("RUN")),
            Err(-5)
        );
        let restored = core::cell::Cell::new(false);
        let result = restart(
            required,
            true,
            || {
                restored.set(true);
                Ok(())
            },
            || {
                assert!(restored.get());
                Err(-62)
            },
        );
        assert_eq!(result, Err(-62));
        assert!(restored.get());
    }

    #[test]
    fn qualified_restart_and_boot_failure() {
        let g15s = Sram::for_profile(0x6030, true);
        assert_eq!(restart(g15s, true, || Err(-5), || Ok(())), Ok(()));
        let no_sram = Sram::for_profile(0x8132, false);
        assert_eq!(
            restart(no_sram, true, || unreachable!(), || Err(-62)),
            Err(-62)
        );
    }
}
