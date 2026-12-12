/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * T6031 (M3 Max) system sleep hardware contracts from the J516c firmware
 * device tree and macOS 27.2 (26B123) static analysis. Shared apertures
 * are recorded here for reference only; hardware activation remains gated
 * by .unavailable_reason until a live trace closes L1-L5:
 *   L1: iBoot/PMP AMCC and DCS boot/retention tables
 *   L2: per-word 266-word four-bank PMGR PS snapshot at commit
 *   L3: wake status clear semantics (+0x00..+0x08) and WDT/AIC ordering
 *   L4: iBoot cold/wake CPM tables beyond CPM+0x40f8 and APSC+0xf8
 *   L5: board-specific SMC/DCP/SEP-DART/GPU payloads and timings
 */

#include <linux/mfd/macsmc.h>

/* startS2RTimer writes PMGR reg[55] + 0x4000, disjoint from /arm-io/wdt. */
#define T6031_COMMIT_PA			0x2a05c4000ULL
#define T6031_COMMIT_VALUE		1U

/* CPU start/stop control (PMGR reg[0] + 0x88000): STOP, SYS, E, P0, P1. */
#define T6031_CPU_START_PA		0x292888000ULL
#define T6031_CPU_START_SIZE		0x14U

/*
 * enableCluster translates logical IDs 1..6 to physical slots 0..5
 * (EACC, PACC0, PACC1, ANE0, DISP_INT, DISP_EXT) in PMGR reg[44].
 */
#define T6031_CLUSTER_CTL_PA		0x292818000ULL
#define T6031_CLUSTER_FIRST_ID		1U
#define T6031_CLUSTER_LAST_ID		6U
#define T6031_CLUSTER_WORD(id)		(4U * ((id) - T6031_CLUSTER_FIRST_ID))
#define T6031_CLUSTER_REQUEST		GENMASK(3, 0)
#define T6031_CLUSTER_BUSY		BIT(4)

/* enableCPMPowerDomainGating and restoreHW use bit 31 in PMGR reg[38]. */
#define T6031_PWRGATE_PA		0x292828000ULL
#define T6031_PWRGATE_CPM(cluster)	(0x100U + 8U * (cluster))
#define T6031_PWRGATE_ENABLE		BIT(31)
#define T6031_PS_SLEEP_DEPTH		GENMASK(29, 28)

/* setCLLTAgentConfig accepts agents 0 and 2 in PMGR reg[43]. */
#define T6031_CLLT_PA			0x2928e0000ULL
#define T6031_CLLT_AGENT0		0x40U
#define T6031_CLLT_AGENT2		0x50U

/*
 * Three cluster CPM windows (PMGR reg[8, 17, 28]). Wake writes a 64-bit
 * 1 at +0x40f8; the remaining cold/resume iBoot CPM tables are open (L4).
 */
#define T6031_CPM_E_PA			0x210e40000ULL
#define T6031_CPM_P0_PA			0x211e40000ULL
#define T6031_CPM_P1_PA			0x212e40000ULL
#define T6031_CPM_SIZE			0xb028U
#define T6031_CPM_RESTORE_OFF		0x40f8U

/* quiesceSOCDPE clears bit 0 of three words in each block of PMGR reg[48]. */
#define T6031_DPE_PA			0x290200000ULL
#define T6031_DPE_SIZE			0x8000U
#define T6031_DPE_BLOCKS		14U
#define T6031_DPE_BLOCK(i)		(0x2400U + (i) * 0x400U)
#define T6031_DPE_WORDS			{ 0x300, 0x0, 0x200 }
#define T6031_DPE_ENABLE		BIT(0)

/*
 * quiesceClockConfig parks five clock muxes in PMGR reg[3].
 * quiescePerfState and restorePerfState step fabric and DCS states in
 * PMGR reg[57]: quiesce requests Fab 4, DCS 8, Fab 3, DCS 6; restore
 * requests Fab 4, DCS 8, DCS 10.
 */
#define T6031_CLKGEN_PA			0x290000000ULL
#define T6031_CLK_MUX_ORDER		{ 0x38070, 0x38078, 0x38074, 0x38068, 0x38064 }
#define T6031_CLK_MUX_KEEP		0x70ffffffU
#define T6031_CLK_MUX_PARK		BIT(31)
#define T6031_CLK_MUX_BUSY		BIT(30)
#define T6031_CLK_PERF_PA		0x29020c000ULL
#define T6031_CLK_PERF_FAB		0x0U
#define T6031_CLK_PERF_DCS		0x400U
#define T6031_CLK_PERF_STATE_MASK	GENMASK(3, 0)
#define T6031_CLK_PERF_BUSY		BIT(31)
#define T6031_CLK_PERF_FAB_STEP		4U
#define T6031_CLK_PERF_FAB_SLEEP	3U
#define T6031_CLK_PERF_DCS_STEP		8U
#define T6031_CLK_PERF_DCS_SLEEP	6U
#define T6031_CLK_PERF_DCS_WAKE		10U

/*
 * _enableKeepAlive saves and zeroes 35 words on disable and restores the
 * saved values on enable in PMGR reg[0] (bank 0) and reg[2] (bank 2).
 */
#define T6031_KEEP_ALIVE_BANK0_PA	0x2929dc000ULL
#define T6031_KEEP_ALIVE_BANK2_PA	0x2922d0000ULL
#define T6031_KEEP_ALIVE_COUNT		35U
#define T6031_KEEP_ALIVE_STRIDE		0x44U

/* AppleH15MCD dynamic power gating (mcc reg[3..10]) and DRAM access disable. */
#define T6031_AMCC(k)			(0x220000000ULL + (u64)(k) * SZ_32M)
#define T6031_DCS_PER_AMCC		4U
#define T6031_DCS_PG(ch)		(0x200020U + (ch) * SZ_2M)
#define T6031_DCS_PG_ENABLE		BIT(8)
#define T6031_DCS_PG_MODE		BIT(12)
#define T6031_DCS_PG_VALUE(old, mode) \
	u32_replace_bits((old) | T6031_DCS_PG_ENABLE, !!(mode), T6031_DCS_PG_MODE)
#define T6031_DRAM_ACCESS_DIS_OFF	0x2030U

/* PMGR's function-toggle_vdd_cio and the SMC will-sleep and quiesce messages. */
#define T6031_VDD_CIO_KEY		_SMC_KEY("pmVC")
#define T6031_VDD_CIO_OFF		0x100U
#define T6031_VDD_CIO_ON		0x101U
#define T6031_SLEEP_EVENT_KEY		SMC_KEY(MBSE)
#define T6031_WILL_SLEEP		SMC_KEY(slpw)
#define T6031_QUIESCE			SMC_KEY(slpa)

/* configMiscCores uses the starting bit from each ADT clusters record. */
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

/* setAPWakeupSources uses kAPWakeupSourcesValidMasks, independently of named IRQs. */
#define T6031_WAKE_LAST_ID	269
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
	.unavailable_reason =
		"T6031 needs live trace: L1 AMCC/DCS, L2 PS, L3 wake/WDT/AIC, L4 CPM, L5 payloads",
	.cpu_cluster_affinity = 1,
	.cpu_clusters = ARRAY_SIZE(t6031_cpu_start_first),
	.cpu_cores_per_cluster = 6,
	.cpu_start_first_bit = t6031_cpu_start_first,
	.cpu_start_trace_c2 = true,
	.cpu_count = 16,
	.cpu_valid = t6031_sleep_cpu_valid,
	.cluster_cpu = {
		T6031_CLUSTER_WORD(1),
		T6031_CLUSTER_WORD(2),
		T6031_CLUSTER_WORD(3),
	},
	.ncluster_cpu = 3,
	.namcc = 8,
	.ndisp = 5,
	/*
	 * ChapelL1 info-leg_scrpad + 1 holds the PMU boot stage. Firmware saves
	 * the prior byte before writing 0x50 for sleep and restores that saved
	 * byte on wake; no constant wake stage is defined.
	 */
	.pmu_usid = 0xb,
	.pmu_sleep_reg = 0xf801,
	.pmu_sleep_val = 0x50,
	.pwrgate_wake = { 0, 0x40 },
	.wake_mask = 0x0c,
	.wake_status = 0x30,
	.wake_words = T6031_WAKE_WORDS,
	.wake_last_word = T6031_WAKE_LAST_WORD,
	.wake_names = t6031_wake_names,
	.nwake_names = ARRAY_SIZE(t6031_wake_names),
};
