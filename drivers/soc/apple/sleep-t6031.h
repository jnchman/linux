/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * T6031 inventory from the J516c firmware device tree. Power-state slots
 * and wake-source IDs describe hardware presence. The sleep sequence
 * and the global CPU-start bits still need a matched entry/wake trace.
 */

/* Candidate packing in cpu-id order. Bases { 0, 6, 12 } also fit all CPUs. */
static const u8 t6031_cpu_start_first[] = { 0, 4, 10 };

static bool t6031_sleep_cpu_valid(u64 mpidr)
{
	switch (mpidr & ~0xffULL) {
	case 0:
		return sleep_cpu_core(mpidr) < 4;
	case 0x10100:
	case 0x10200:
		return sleep_cpu_core(mpidr) < 6;
	default:
		return false;
	}
}

#define T6031_WAKE_LAST_ID	172
#define T6031_WAKE_WORDS	(T6031_WAKE_LAST_ID / 32 + 1)
#define T6031_WAKE_LAST_WORD	GENMASK(T6031_WAKE_LAST_ID % 32, 0)

static const struct apple_sleep_wake_name t6031_wake_names[] = {
	{ 13, "AOP.GPIO.IRQ4" },
	{ 15, "AOP.GPIO.IRQ6" },
	{ 29, "AOP.OutboxNotEmpty" },
	{ 30, "AOP.CPUWakeupAP" },
	{ 43, "NUB.WakeupAP" },
	{ 46, "NUB.GPIO.IRQ2" },
	{ 52, "NUB.APWatchdog" },
	{ 53, "NUB.APWakeupTime" },
	{ 54, "NUB.SPMI0Sw0IRQ" },
	{ 55, "NUB.SPMI0Sw1IRQ" },
	{ 57, "NUB.SPMI0Sw3IRQ" },
	{ 108, "SMC.CPUWakeupAP" },
	{ 113, "SMC.OutboxNotEmpty" },
	{ 140, "ATC0.PMGRCIOWakeup" },
	{ 141, "ATC1.PMGRCIOWakeup" },
	{ 142, "ATC2.PMGRCIOWakeup" },
	{ 143, "ATC3.PMGRCIOWakeup" },
	{ 144, "ATC0.PMGRUSBWakeup" },
	{ 145, "ATC1.PMGRUSBWakeup" },
	{ 146, "ATC2.PMGRUSBWakeup" },
	{ 147, "ATC3.PMGRUSBWakeup" },
	{ 172, "MTP.DOCK.CHANNELS.AP0.IRQ" },
};

static const struct apple_sleep_soc t6031_sleep_soc = {
	.unavailable_reason = "T6031 CPU-start and suspend sequence unverified",
	.cpu_cluster_affinity = 1,
	.cpu_clusters = ARRAY_SIZE(t6031_cpu_start_first),
	.cpu_cores_per_cluster = 6,
	.cpu_start_first_bit = t6031_cpu_start_first,
	.cpu_start_trace_c2 = true,
	.cpu_count = 16,
	.cpu_valid = t6031_sleep_cpu_valid,
	.namcc = 8,
	.ndisp = 5,
	.wake_words = T6031_WAKE_WORDS,
	.wake_last_word = T6031_WAKE_LAST_WORD,
	.wake_names = t6031_wake_names,
	.nwake_names = ARRAY_SIZE(t6031_wake_names),
};
