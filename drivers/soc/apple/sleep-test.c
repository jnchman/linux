// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * Included by sleep.c: each matched SoC's data. A word a list names but the SoC's full list
 * lacks is skipped silently at the wake, and a duplicate splits its books.
 */
#include <kunit/device.h>
#include <kunit/test.h>
#include <linux/range.h>

/* Qualified, commit-gated and explicitly unavailable inventory-only profiles. */
static const char *const apple_sleep_test_profiles[] = {
	"apple,t8140-sleep",
	"apple,t8132-sleep",
	"apple,t8142-sleep",
	"apple,t8152-sleep",
	"apple,t6040-sleep",
	"apple,t6050-sleep",
	"apple,t6050-j716c-sleep",
	"apple,t6000-sleep",
	"apple,t8103-sleep",
	"apple,t8112-sleep",
	"apple,t8122-sleep",
	"apple,t6030-sleep",
	"apple,t6031-sleep",
	"apple,t6020-sleep",
};

/*
 * Region-based profiles, and those whose operations drive every word themselves (T8103),
 * keep their words in their own tables, not in the shared lists checked here.
 */
static bool apple_sleep_test_own_tables(const struct apple_sleep_soc *soc)
{
	return soc->regions || (!soc->ps_all.count && !soc->ps_adt);
}

/* A SoC's full list, or NULL where it is the board's ADT's: nothing to check it against. */
static const struct apple_sleep_words *
apple_sleep_test_full_list(const struct apple_sleep_soc *soc, const struct apple_sleep_words *w)
{
	return soc->ps_adt && !w->count ? NULL : w;
}

static bool apple_sleep_test_has(const struct apple_sleep_words *all, u32 offset)
{
	return all && sleep_ps_find(all->offset, all->count, offset) >= 0;
}

static void apple_sleep_test_in(struct kunit *test, const char *compat, const char *list,
				const struct apple_sleep_words *all, u32 offset)
{
	if (!all)
		return;
	KUNIT_EXPECT_TRUE_MSG(test, apple_sleep_test_has(all, offset),
			      "%s: %s word %#x isn't in its full list", compat, list, offset);
}

static void apple_sleep_test_list_in(struct kunit *test, const char *compat, const char *list,
				     const struct apple_sleep_words *all,
				     const struct apple_sleep_words *words)
{
	int i;

	for (i = 0; i < words->count; i++)
		apple_sleep_test_in(test, compat, list, all, words->offset[i]);
}

static void apple_sleep_test_full(struct kunit *test, const char *compat, const char *list,
				  const struct apple_sleep_words *all)
{
	int i;

	if (!all)
		return;
	KUNIT_EXPECT_GT_MSG(test, all->count, 0, "%s: %s is empty", compat, list);
	for (i = 0; i < all->count; i++) {
		KUNIT_EXPECT_EQ_MSG(test, all->offset[i] % 4, 0, "%s: %s word %#x", compat, list,
				    all->offset[i]);
		KUNIT_EXPECT_EQ_MSG(test, sleep_ps_find(all->offset, all->count, all->offset[i]), i,
				    "%s: %s has %#x twice", compat, list, all->offset[i]);
	}
}

static void apple_sleep_test_known_profiles(struct kunit *test)
{
	const struct of_device_id *id;
	int n = 0;

	for (id = apple_sleep_of_match; id->compatible[0]; id++, n++) {
		KUNIT_EXPECT_NOT_NULL_MSG(test, id->data, "%s has no data", id->compatible);
		KUNIT_ASSERT_LT(test, n, ARRAY_SIZE(apple_sleep_test_profiles));
		KUNIT_EXPECT_STREQ(test, id->compatible, apple_sleep_test_profiles[n]);
		if (!strcmp(id->compatible, "apple,t8142-sleep") ||
		    !strcmp(id->compatible, "apple,t8152-sleep") ||
		    !strcmp(id->compatible, "apple,t8122-sleep")) {
			const struct apple_sleep_soc *soc = id->data;

			KUNIT_ASSERT_NOT_NULL(test, soc);
			KUNIT_EXPECT_TRUE(test, soc->derived);
			/* T8142 has run full sleeps and wakes; T8122 and T8152 have not. */
			KUNIT_EXPECT_EQ(test, (int)soc->untested,
					strcmp(id->compatible, "apple,t8142-sleep") != 0);
		} else if (!strcmp(id->compatible, "apple,t8112-sleep") ||
			   !strcmp(id->compatible, "apple,t6020-sleep")) {
			const struct apple_sleep_soc *soc = id->data;

			KUNIT_ASSERT_NOT_NULL(test, soc);
			KUNIT_EXPECT_TRUE(test, soc->untested);
		}
	}
	KUNIT_EXPECT_EQ(test, n, ARRAY_SIZE(apple_sleep_test_profiles));
}

static void apple_sleep_test_words(struct kunit *test)
{
	const struct of_device_id *id;

	for (id = apple_sleep_of_match; id->compatible[0]; id++) {
		const struct apple_sleep_soc *soc = id->data;
		const struct apple_sleep_domains *d = &soc->ps;
		const struct apple_sleep_words *all, *aon;
		const char *c = id->compatible;
		u32 named[] = {
			d->disp[0][0], d->disp[0][1], d->disp[0][2], d->disp[1][0], d->disp[1][1],
			d->disp[1][2], d->sio_cpu, d->sep, d->usb_aon, d->usb_common, d->usb,
			d->ap_tmm, d->gpio, d->ans, d->apcie_gp, d->apcie_sys_gp, d->apcie_st,
			d->apcie_sys_st, d->apcie_phy_sw,
		};
		int i;

		if (apple_sleep_test_own_tables(soc))
			continue;
		all = apple_sleep_test_full_list(soc, &soc->ps_all);
		aon = apple_sleep_test_full_list(soc, &soc->ps_aon_all);
		apple_sleep_test_full(test, c, "ps_all", all);
		apple_sleep_test_full(test, c, "ps_aon_all", aon);
		/* 0: a word the SoC doesn't name (a second display, T8142's USB words). */
		for (i = 0; i < ARRAY_SIZE(named); i++)
			if (named[i])
				apple_sleep_test_in(test, c, "named", all, named[i]);
		/* A SoC with derived data only reads its debug switch, outside the lists. */
		if (!soc->derived)
			apple_sleep_test_in(test, c, "debug switch", aon, soc->ps_aon_debug_switch);
		apple_sleep_test_list_in(test, c, "ps_macos_on", all, &soc->ps_macos_on);
		apple_sleep_test_list_in(test, c, "ps_macos_off", all, &soc->ps_macos_off);
		apple_sleep_test_list_in(test, c, "ps_wake_order", all, &soc->ps_wake_order);
		apple_sleep_test_list_in(test, c, "ps_still_on", all, &soc->ps_still_on);
		apple_sleep_test_list_in(test, c, "ps_aon_macos_off", aon, &soc->ps_aon_macos_off);
		apple_sleep_test_list_in(test, c, "ps_aon_macos_no_auto", aon,
					 &soc->ps_aon_macos_no_auto);
		apple_sleep_test_list_in(test, c, "ps_aon_wake_order", aon,
					 &soc->ps_aon_wake_order);
		apple_sleep_test_list_in(test, c, "s2idle_ps_off", all,
					 &soc->s2idle_ps_off);
		apple_sleep_test_list_in(test, c, "s2idle_ps_extra", all,
					 &soc->s2idle_ps_extra);
		apple_sleep_test_list_in(test, c, "s2idle_aon_off", aon,
					 &soc->s2idle_aon_off);
		apple_sleep_test_list_in(test, c, "s2idle_aon_auto", aon,
					 &soc->s2idle_aon_auto);
		for (i = 0; i < soc->nstray; i++)
			apple_sleep_test_in(test, c, soc->stray[i].name, all, soc->stray[i].offset);
		for (i = 0; i < soc->ngate_off; i++)
			apple_sleep_test_in(test, c, soc->gate_off[i].name, all,
					    soc->gate_off[i].offset);
		for (i = 0; i < soc->ngate_coprocs; i++) {
			const struct apple_sleep_gate_coproc *g = &soc->gate_coprocs[i];

			KUNIT_EXPECT_TRUE(test, g->path[0] == '/');
			if (g->ps_ro) {
				KUNIT_EXPECT_NE(test, g->ps, 0U);
				KUNIT_EXPECT_EQ(test, g->ps % 4, 0U);
				KUNIT_EXPECT_FALSE_MSG(test, apple_sleep_test_has(all, g->ps),
						       "%s: %s read-only word %#x is in ps_all",
						       c, g->path, g->ps);
			} else if (g->ps) {
				apple_sleep_test_in(test, c, g->path, all, g->ps);
			}
		}
	}
}

/* Every matched SoC brings its own operations for each SoC-specific step. */
static void apple_sleep_test_ops(struct kunit *test)
{
	const struct of_device_id *id;

	for (id = apple_sleep_of_match; id->compatible[0]; id++) {
		const struct apple_sleep_soc *soc = id->data;
		const struct apple_sleep_ops *ops = soc->ops;

		if (soc->unavailable_reason) {
			KUNIT_EXPECT_EQ(test, apple_sleep_profile_validate(soc), -EOPNOTSUPP);
			continue;
		}
		KUNIT_EXPECT_EQ(test, apple_sleep_profile_validate(soc), 0);
		KUNIT_ASSERT_NOT_NULL_MSG(test, ops, "%s has no operations", id->compatible);
		KUNIT_EXPECT_NOT_NULL(test, ops->deep_wfi_arm);
		/* Its own irreversible steps and preparation, or the shared ones around these two */
		if (ops->commit_regs) {
			KUNIT_EXPECT_NOT_NULL(test, ops->prepare_regs);
			KUNIT_EXPECT_NOT_NULL(test, ops->undo_regs);
			KUNIT_EXPECT_NOT_NULL(test, ops->display_off);
		} else {
			KUNIT_EXPECT_NOT_NULL(test, ops->lower_io);
			KUNIT_EXPECT_NOT_NULL(test, ops->last_mile);
		}
		KUNIT_EXPECT_NOT_NULL(test, ops->resume);
		KUNIT_EXPECT_NOT_NULL(test, ops->wake);
		KUNIT_EXPECT_NOT_NULL(test, ops->aic_mask_all);
		KUNIT_EXPECT_NOT_NULL(test, ops->aic_ack);
		KUNIT_EXPECT_NOT_NULL(test, ops->aic_restore);
	}
}

/* The books keep one bit for each stray word and one gate for each coprocessor. */
static void apple_sleep_test_books(struct kunit *test)
{
	const struct of_device_id *id;

	for (id = apple_sleep_of_match; id->compatible[0]; id++) {
		const struct apple_sleep_soc *soc = id->data;

		KUNIT_EXPECT_LE(test, soc->nstray, BITS_PER_LONG);
		KUNIT_EXPECT_LE(test, soc->ngate_coprocs,
				ARRAY_SIZE(((struct apple_sleep *)0)->gate));
	}
}

static void apple_sleep_test_wake_names(struct kunit *test)
{
	const struct of_device_id *id;

	for (id = apple_sleep_of_match; id->compatible[0]; id++) {
		const struct apple_sleep_soc *soc = id->data;
		int i, j;

		/* A profile without a "wake" block (T6040 arms its own) has no last word */
		if (soc->regions || !soc->wake_words)
			continue;
		KUNIT_EXPECT_NE(test, soc->wake_last_word, 0);
		for (i = 0; i < soc->nwake_names; i++) {
			u32 n = soc->wake_names[i].id;

			KUNIT_EXPECT_LT_MSG(test, n, soc->wake_words * 32, "%s",
					    soc->wake_names[i].name);
			if (n / 32 == soc->wake_words - 1)
				KUNIT_EXPECT_TRUE_MSG(test, soc->wake_last_word & BIT(n % 32), "%s",
						      soc->wake_names[i].name);
			for (j = 0; j < i; j++)
				KUNIT_EXPECT_NE(test, soc->wake_names[j].id, n);
		}
	}
}

/* The SoC's counts fit the driver's arrays, and each list is set. */
static void apple_sleep_test_layout(struct kunit *test)
{
	const struct of_device_id *id;

	for (id = apple_sleep_of_match; id->compatible[0]; id++) {
		const struct apple_sleep_soc *soc = id->data;

		/* Its memory controller and NI words are its operations' own, too. */
		if (apple_sleep_test_own_tables(soc))
			continue;
		KUNIT_EXPECT_GE(test, soc->ncluster_cpu, 1);
		KUNIT_EXPECT_LE(test, soc->ncluster_cpu, SLEEP_CPU_CLUSTERS_MAX);
		KUNIT_EXPECT_GT(test, soc->cpu_start_stride, 0);
		KUNIT_EXPECT_LE(test, soc->nclk_mux_parked, SLEEP_CLK_MUX_MAX);
		KUNIT_EXPECT_LE(test, soc->ncllt, SLEEP_CLLT_MAX);
		/* T6030 steps its memory controller via DT sequences rather than the shared MCC list. */
		if (soc->ops != &t6030_sleep_ops)
			KUNIT_EXPECT_GE(test, soc->nmcc, 1);
		KUNIT_EXPECT_LE(test, soc->nmcc, MCC_CHANNELS);
		KUNIT_EXPECT_LE(test, soc->namcc, SLEEP_AMCC_MAX);
		/* Each SoC NI table is mapped 0x80 bytes long (the T8142 sleep node). */
		KUNIT_EXPECT_LE(test, soc->nsocni, SLEEP_SOCNI_MAX);
		KUNIT_EXPECT_EQ(test, !!soc->socni_words, !!soc->nsocni);
		for (int j = 0; j < soc->nsocni; j++)
			KUNIT_EXPECT_LE(test, soc->socni_words[j] * 4, 0x80);
		KUNIT_EXPECT_GE(test, soc->wake_words, 1);
		KUNIT_EXPECT_LE(test, soc->wake_words, WAKE_WORDS);
		KUNIT_EXPECT_GE(test, soc->wake_status, soc->wake_mask + soc->wake_words * 4);
		KUNIT_EXPECT_LT(test, soc->pmu_usid, 16);
		/* PS write-disable words: in "ps" (0x18000 on T8142), aligned, one bit each */
		KUNIT_EXPECT_LE(test, soc->nps_wr_dis, SLEEP_PS_WR_DIS_MAX);
		for (int i = 0; i < soc->nps_wr_dis; i++) {
			KUNIT_EXPECT_EQ(test, soc->ps_wr_dis[i].offset % 4, 0);
			KUNIT_EXPECT_LT(test, soc->ps_wr_dis[i].offset, 0x18000);
			KUNIT_EXPECT_LT(test, soc->ps_wr_dis[i].bit, 32);
		}
	}
}

static void apple_sleep_test_t6050(struct kunit *test)
{
	KUNIT_EXPECT_EQ(test, t6050_sleep_plan_complex_request(0xf, NULL), -EINVAL);
	KUNIT_EXPECT_NOT_NULL(test, t6050_sleep_soc.ops->commit_regs);
	KUNIT_EXPECT_NOT_NULL(test, t6050_sleep_soc.ops->display_off);
	KUNIT_EXPECT_EQ(test, sleep_region_validate(t6050_sleep_soc.regions), 0);
	KUNIT_EXPECT_EQ(test, t6050_sleep_soc.cpu_cluster_affinity, 1U);
	KUNIT_EXPECT_EQ(test, t6050_sleep_soc.cpu_start_stride, 6U);
}

/* The Max extends, rather than replaces or reorders, the common inventory. */
static void apple_sleep_test_j716c_inventory(struct kunit *test)
{
	const struct apple_sleep_words *common = &t6050_region_profile.power;
	const struct apple_sleep_words *max = &t6050_j716c_region_profile.power;
	unsigned int i, group, lane;
	static const u32 amcc_base[] = { 0x418, 0x498, 0x518, 0x598 };

	KUNIT_ASSERT_EQ(test, sleep_region_validate(&t6050_j716c_region_profile), 0);
	KUNIT_ASSERT_EQ(test, max->count, common->count + 22);
	for (i = 0; i < common->count; i++)
		KUNIT_EXPECT_EQ(test, max->offset[i], common->offset[i]);
	for (group = 0; group < ARRAY_SIZE(amcc_base); group++)
		for (lane = 0; lane < 4; lane++) {
			u32 word = SLEEP_REGION_WORD(T6050_PS_MEDIA, amcc_base[group] + 8 * lane);

			KUNIT_EXPECT_TRUE(test, apple_sleep_test_has(max, word));
			KUNIT_EXPECT_FALSE(test, apple_sleep_test_has(common, word));
		}
	KUNIT_EXPECT_TRUE(test, apple_sleep_test_has(max,
			  SLEEP_REGION_WORD(T6050_PS_MEDIA, 0x1f0)));
	KUNIT_EXPECT_FALSE(test, apple_sleep_test_has(common,
			   SLEEP_REGION_WORD(T6050_PS_MEDIA, 0x1f0)));
	for (i = 0; i < 5; i++) {
		u32 word = SLEEP_REGION_WORD(T6050_PS_MEDIA, 0x8028 + 8 * i);

		KUNIT_EXPECT_TRUE(test, apple_sleep_test_has(max, word));
		KUNIT_EXPECT_FALSE(test, apple_sleep_test_has(common, word));
	}
}

/* An inventory must never authorize unqualified hardware entry callbacks. */
static void apple_sleep_test_unavailable(struct kunit *test)
{
	struct apple_sleep_soc incomplete = t6050_j716c_sleep_soc;

	incomplete.unavailable_reason = "not qualified";
	KUNIT_EXPECT_EQ(test, apple_sleep_profile_validate(&incomplete), -EOPNOTSUPP);
	/* Deleting the explanation alone still cannot enable a profile without operations. */
	incomplete.unavailable_reason = NULL;
	incomplete.ops = NULL;
	KUNIT_EXPECT_EQ(test, apple_sleep_profile_validate(&incomplete), -EINVAL);
}

/* The J716c runs the J714s's steps: only its map, inventory, board and PMP differ. */
static void apple_sleep_test_j716c_full(struct kunit *test)
{
	const struct apple_sleep_soc *max = &t6050_j716c_sleep_soc, *pro = &t6050_sleep_soc;
	struct apple_sleep_ops ops = *max->ops;
	struct apple_sleep *state = kunit_kzalloc(test, sizeof(*state), GFP_KERNEL);
	unsigned int i;

	KUNIT_ASSERT_NOT_NULL(test, state);
	KUNIT_EXPECT_EQ(test, apple_sleep_profile_validate(max), 0);
	KUNIT_EXPECT_PTR_EQ(test, max->unavailable_reason, NULL);
	KUNIT_EXPECT_STREQ(test, max->machine, "apple,j716c");
	KUNIT_EXPECT_PTR_EQ(test, max->regions, &t6050_j716c_region_profile);
	KUNIT_EXPECT_EQ(test, sleep_region_validate(max->regions), 0);
	KUNIT_EXPECT_EQ(test, max->regions->ntables, pro->regions->ntables);
	for (i = 0; i < max->regions->ntables; i++)
		KUNIT_EXPECT_MEMEQ(test, &max->regions->table[i], &pro->regions->table[i],
				   sizeof(pro->regions->table[i]));
	KUNIT_EXPECT_TRUE(test, max->pmp_unstarted);
	KUNIT_EXPECT_TRUE(test, max->ops->map_regs == t6050_j716c_sleep_map);
	ops.map_regs = pro->ops->map_regs;
	KUNIT_EXPECT_MEMEQ(test, &ops, pro->ops, sizeof(ops));
	KUNIT_EXPECT_PTR_EQ(test, max->smc_policy, pro->smc_policy);
	KUNIT_EXPECT_PTR_EQ(test, max->gate_coprocs, pro->gate_coprocs);
	KUNIT_EXPECT_EQ(test, max->ngate_coprocs, pro->ngate_coprocs);
	KUNIT_EXPECT_PTR_EQ(test, max->gate_off, pro->gate_off);
	KUNIT_EXPECT_EQ(test, max->ngate_off, pro->ngate_off);
	KUNIT_EXPECT_EQ(test, max->strict_gate_inventory, pro->strict_gate_inventory);
	KUNIT_EXPECT_EQ(test, max->early_context, pro->early_context);
	KUNIT_EXPECT_EQ(test, max->own_wake, pro->own_wake);
	KUNIT_EXPECT_EQ(test, max->spmi_notify_sleep, pro->spmi_notify_sleep);
	KUNIT_EXPECT_EQ(test, max->boot_mpidr, pro->boot_mpidr);
	KUNIT_EXPECT_EQ(test, max->cpu_count, pro->cpu_count);
	KUNIT_EXPECT_EQ(test, max->cpu_cluster_affinity, pro->cpu_cluster_affinity);
	KUNIT_EXPECT_EQ(test, max->cpu_clusters, pro->cpu_clusters);
	KUNIT_EXPECT_EQ(test, max->cpu_cores_per_cluster, pro->cpu_cores_per_cluster);
	KUNIT_EXPECT_EQ(test, max->cpu_start_stride, pro->cpu_start_stride);
	KUNIT_EXPECT_PTR_EQ(test, max->cpu_valid, pro->cpu_valid);
	KUNIT_EXPECT_EQ(test, max->ndisp, pro->ndisp);
	KUNIT_EXPECT_MEMEQ(test, &max->ps, &pro->ps, sizeof(max->ps));
	/* Every word the J714s's steps name by index is the J716c's too, at the same index. */
	for (i = 0; i < pro->regions->power.count; i++)
		KUNIT_EXPECT_EQ(test, max->regions->power.offset[i], pro->regions->power.offset[i]);
	state->soc = max;
	KUNIT_EXPECT_TRUE(test, apple_sleep_t6050_full(state));
	state->soc = pro;
	KUNIT_EXPECT_TRUE(test, apple_sleep_t6050_full(state));
}

/* The J714s's profile is as it was: its own map, its inventory, a PMP that runs. */
static void apple_sleep_test_j714s_unchanged(struct kunit *test)
{
	const struct apple_sleep_soc *pro = &t6050_sleep_soc;

	KUNIT_EXPECT_PTR_EQ(test, pro->unavailable_reason, NULL);
	KUNIT_EXPECT_STREQ(test, pro->machine, "apple,j714s");
	KUNIT_EXPECT_PTR_EQ(test, pro->ops, &t6050_sleep_ops);
	KUNIT_EXPECT_TRUE(test, pro->ops->map_regs == t6050_sleep_map_regs);
	KUNIT_EXPECT_PTR_EQ(test, pro->regions, &t6050_region_profile);
	KUNIT_EXPECT_PTR_EQ(test, pro->regions->power.offset, &t6050_ps_all[0]);
	KUNIT_EXPECT_EQ(test, pro->regions->power.count, ARRAY_SIZE(t6050_ps_all));
	KUNIT_EXPECT_FALSE(test, pro->pmp_unstarted);
	KUNIT_EXPECT_EQ(test, apple_sleep_profile_validate(pro), 0);
}

static void apple_sleep_test_region_rejects_bad_inventory(struct kunit *test)
{
	struct apple_sleep_region_profile p = t6050_j716c_region_profile;
	u32 words[] = { SLEEP_REGION_WORD(T6050_PS_MEDIA, 0x418),
			SLEEP_REGION_WORD(T6050_PS_MEDIA, 0x418) };

	p.power = (struct apple_sleep_words)SLEEP_WORDS(words);
	KUNIT_EXPECT_EQ(test, sleep_region_validate(&p), -EINVAL);
	words[1] = SLEEP_REGION_WORD(T6050_PS_MEDIA, 0xc000);
	KUNIT_EXPECT_EQ(test, sleep_region_validate(&p), -EINVAL);
	words[1] = SLEEP_REGION_WORD(T6050_CLK, 0x418);
	KUNIT_EXPECT_EQ(test, sleep_region_validate(&p), -EINVAL);
}

struct apple_sleep_test_wdt_saved {
	struct device *dev;
	void (*restore)(void *data);
	void *data;
	bool owned;
};

struct apple_sleep_test_wdt_ctx {
	u32 *wdt_regs;
	int calls;
	u32 ctl_at_restore;
	bool owned_at_restore;
};

struct apple_sleep_test_wdt_state {
	struct device dev1;
	struct device dev2;
	u32 fake_wdt[16];
	struct apple_sleep_test_wdt_saved saved;
};

static void apple_sleep_test_wdt_restore_global(void *data)
{
	struct apple_sleep_test_wdt_saved *saved = data;
	unsigned long flags;

	spin_lock_irqsave(&apple_sleep_wdt_lock, flags);
	apple_sleep_wdt_dev = saved->dev;
	apple_sleep_wdt_restore = saved->restore;
	apple_sleep_wdt_data = saved->data;
	apple_sleep_wd2_owned = saved->owned;
	spin_unlock_irqrestore(&apple_sleep_wdt_lock, flags);
}

static void apple_sleep_test_wdt_restore_cb(void *data)
{
	struct apple_sleep_test_wdt_ctx *ctx = data;

	ctx->calls++;
	ctx->ctl_at_restore = ctx->wdt_regs[WDT_WD2_CTL / 4];
	ctx->owned_at_restore = apple_sleep_wd2_owned;
}

static void apple_sleep_test_wdt_handoff(struct kunit *test)
{
	struct resource t6050_sleep_wdt = DEFINE_RES_MEM(0x28836c000ULL, 0x4000);
	struct resource t6050_dev_wdt = DEFINE_RES_MEM(0x28836c000ULL, 0x4000);
	struct resource t8142_sleep_wdt = DEFINE_RES_MEM(0x23d2b0000ULL, 0x30);
	struct resource t8142_dev_wdt = DEFINE_RES_MEM(0x23d2b0000ULL, 0x4000);
	struct resource die1_wdt = DEFINE_RES_MEM(0x228836c000ULL, 0x4000);
	struct apple_sleep_test_wdt_state *st;
	struct apple_sleep_test_wdt_ctx ctx;
	unsigned long flags;

	st = kunit_kzalloc(test, sizeof(*st), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, st);

	/* Isolate global handoff state so a probed apple_wdt on J714S/J716C is untouched. */
	spin_lock_irqsave(&apple_sleep_wdt_lock, flags);
	st->saved.dev = apple_sleep_wdt_dev;
	st->saved.restore = apple_sleep_wdt_restore;
	st->saved.data = apple_sleep_wdt_data;
	st->saved.owned = apple_sleep_wd2_owned;
	apple_sleep_wdt_dev = NULL;
	apple_sleep_wdt_restore = NULL;
	apple_sleep_wdt_data = NULL;
	apple_sleep_wd2_owned = false;
	spin_unlock_irqrestore(&apple_sleep_wdt_lock, flags);
	KUNIT_ASSERT_EQ(test,
			kunit_add_action_or_reset(test, apple_sleep_test_wdt_restore_global,
						  &st->saved), 0);

	ctx = (struct apple_sleep_test_wdt_ctx){ .wdt_regs = st->fake_wdt };

	/* Block matching compares resource start across differing map sizes. */
	KUNIT_EXPECT_TRUE(test, apple_sleep_wdt_same_block(&t6050_sleep_wdt, &t6050_dev_wdt));
	KUNIT_EXPECT_TRUE(test, apple_sleep_wdt_same_block(&t8142_sleep_wdt, &t8142_dev_wdt));
	KUNIT_EXPECT_FALSE(test, apple_sleep_wdt_same_block(&t6050_sleep_wdt, &die1_wdt));
	KUNIT_EXPECT_FALSE(test, apple_sleep_wdt_same_block(NULL, &t6050_dev_wdt));
	KUNIT_EXPECT_FALSE(test, apple_sleep_wdt_same_block(&t6050_sleep_wdt, NULL));

	/* Invalid arguments and unmatched watchdogs. */
	KUNIT_EXPECT_EQ(test, apple_sleep_wdt_register_matched(NULL, true,
							       apple_sleep_test_wdt_restore_cb,
							       &ctx), -EINVAL);
	KUNIT_EXPECT_EQ(test, apple_sleep_wdt_register_matched(&st->dev1, true, NULL, &ctx),
			-EINVAL);
	KUNIT_EXPECT_EQ(test, apple_sleep_wdt_register_matched(&st->dev2, false,
							       apple_sleep_test_wdt_restore_cb,
							       &ctx), 0);
	KUNIT_EXPECT_FALSE(test, apple_sleep_wdt_active(&st->dev2));

	/* Matching watchdog claims the single slot; a second claiming it gets -EBUSY. */
	KUNIT_EXPECT_EQ(test, apple_sleep_wdt_register_matched(&st->dev1, true,
							       apple_sleep_test_wdt_restore_cb,
							       &ctx), 0);
	KUNIT_EXPECT_EQ(test, apple_sleep_wdt_register_matched(&st->dev2, true,
							       apple_sleep_test_wdt_restore_cb,
							       &ctx), -EBUSY);
	KUNIT_EXPECT_EQ(test, apple_sleep_wdt_register_matched(&st->dev2, false,
							       apple_sleep_test_wdt_restore_cb,
							       &ctx), 0);
	KUNIT_EXPECT_FALSE(test, apple_sleep_wdt_active(&st->dev1));

	/* Ownership applies only to the registered watchdog; .end orders CTL=0, restore, clear. */
	spin_lock_irqsave(&apple_sleep_wdt_lock, flags);
	apple_sleep_wd2_owned = true;
	spin_unlock_irqrestore(&apple_sleep_wdt_lock, flags);
	KUNIT_EXPECT_TRUE(test, apple_sleep_wdt_active(&st->dev1));
	KUNIT_EXPECT_FALSE(test, apple_sleep_wdt_active(&st->dev2));

	st->fake_wdt[WDT_WD2_CTL / 4] = 1;
	apple_sleep_wdt_end((void __iomem __force *)st->fake_wdt);
	KUNIT_EXPECT_EQ(test, ctx.calls, 1);
	KUNIT_EXPECT_EQ(test, ctx.ctl_at_restore, 0u);
	KUNIT_EXPECT_TRUE(test, ctx.owned_at_restore);
	KUNIT_EXPECT_FALSE(test, apple_sleep_wdt_active(&st->dev1));

	/* Unregistering a non-holder leaves the slot intact; unregistering the holder frees it. */
	apple_sleep_wdt_unregister(&st->dev2);
	KUNIT_EXPECT_EQ(test, apple_sleep_wdt_register_matched(&st->dev2, true,
							       apple_sleep_test_wdt_restore_cb,
							       &ctx), -EBUSY);
	apple_sleep_wdt_unregister(&st->dev1);
	KUNIT_EXPECT_EQ(test, apple_sleep_wdt_register_matched(&st->dev2, true,
							       apple_sleep_test_wdt_restore_cb,
							       &ctx), 0);
	apple_sleep_wdt_unregister(&st->dev2);
}

static bool apple_sleep_test_spmi_wake_armed(struct device *dev, unsigned int hwirq)
{
	const unsigned long *armed = dev_get_drvdata(dev);

	return test_bit(hwirq, armed);
}

static void apple_sleep_test_t6050_spmi_ack(struct kunit *test)
{
	DECLARE_BITMAP(armed, 32 * T6050_SPMI_SRC_WORDS) = {};
	struct device bus = { .driver_data = armed };
	u32 first = BIT(2) | BIT(11) | BIT(15);
	u32 later = BIT(4) | BIT(31);

	set_bit(2, armed);
	set_bit(15, armed);
	set_bit(127, armed);
	KUNIT_EXPECT_EQ(test, t6050_spmi_ack_mask(first, 0, &bus,
						apple_sleep_test_spmi_wake_armed), (u32)BIT(11));
	KUNIT_EXPECT_EQ(test, t6050_spmi_ack_mask(later, 3, &bus,
						apple_sleep_test_spmi_wake_armed), (u32)BIT(4));
	KUNIT_EXPECT_EQ(test, t6050_spmi_ack_mask(later, 2, &bus,
						apple_sleep_test_spmi_wake_armed), later);
	KUNIT_EXPECT_EQ(test, t6050_spmi_ack_mask(first, 0, NULL,
						apple_sleep_test_spmi_wake_armed), first);
	bitmap_zero(armed, 32 * T6050_SPMI_SRC_WORDS);
	KUNIT_EXPECT_EQ(test, t6050_spmi_ack_mask(first, 0, &bus,
						apple_sleep_test_spmi_wake_armed), first);
}

struct apple_sleep_test_apcie_child {
	int devfn;
	int slot;
};

static void apple_sleep_test_apcie_children(struct kunit *test, struct apple_sleep *s,
					    const struct apple_sleep_test_apcie_child *c,
					    unsigned int n)
{
	static u32 fake_port[APCIE_SLEEP_PORTS_MAX], fake_phy[APCIE_SLEEP_PORTS_MAX];
	unsigned int i;
	int slot;

	/* What apple_sleep_map_apcie() does per available child, with the blocks mapped. */
	for (i = 0; i < n; i++) {
		slot = apple_sleep_apcie_slot(s, c[i].devfn);
		KUNIT_EXPECT_EQ_MSG(test, slot, c[i].slot, "child %u (devfn %d)", i, c[i].devfn);
		if (slot >= 0)
			apple_sleep_apcie_add_port(s, slot,
					(void __iomem __force *)&fake_port[s->napcie_ports],
					(void __iomem __force *)&fake_phy[s->napcie_ports], true);
	}
}

/*
 * Ports are keyed by the PCI slot, decoded as the PERST# lookup decodes it: two functions
 * of one slot are one port, mapped and stopped once, and a second function never takes
 * another port's entry.
 */
static void apple_sleep_test_apcie_slots(struct kunit *test)
{
	/* Radio in slot 0 with two functions, Ethernet in slot 2 (J773g-like). */
	static const struct apple_sleep_test_apcie_child two_fn[] = {
		{ PCI_DEVFN(0, 0), 0 },
		{ PCI_DEVFN(0, 1), -EEXIST },
		{ PCI_DEVFN(2, 0), 2 },
	};
	/* Extra functions come before the fourth port: the array still holds all four. */
	static const struct apple_sleep_test_apcie_child full[] = {
		{ PCI_DEVFN(0, 0), 0 },
		{ PCI_DEVFN(0, 1), -EEXIST },
		{ PCI_DEVFN(2, 0), 2 },
		{ PCI_DEVFN(2, 3), -EEXIST },
		{ -EINVAL, -EINVAL },
		{ PCI_DEVFN(1, 0), 1 },
		{ PCI_DEVFN(0, 2), -EEXIST },
		{ PCI_DEVFN(3, 0), 3 },
		{ PCI_DEVFN(3, 1), -EEXIST },
		{ PCI_DEVFN(4, 0), -ENOSPC },
	};
	static const int full_order[] = { 0, 2, 1, 3 };
	struct apple_sleep *s;
	unsigned int i;

	s = kunit_kzalloc(test, sizeof(*s), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, s);
	apple_sleep_test_apcie_children(test, s, two_fn, ARRAY_SIZE(two_fn));
	KUNIT_ASSERT_EQ(test, s->napcie_ports, 2u);
	KUNIT_EXPECT_EQ(test, s->apcie_ports[0].idx, 0);
	KUNIT_EXPECT_EQ(test, s->apcie_ports[1].idx, 2);
	KUNIT_EXPECT_PTR_NE(test, s->apcie_ports[0].port, s->apcie_ports[1].port);
	/* PERST# from the slot 2 node lands on that port only. */
	apple_sleep_set_apcie_perst(s, PCI_SLOT(PCI_DEVFN(2, 0)), 17, true);
	KUNIT_EXPECT_EQ(test, s->apcie_ports[0].perst, -1);
	KUNIT_EXPECT_EQ(test, s->apcie_ports[1].perst, 17);
	KUNIT_EXPECT_TRUE(test, s->apcie_ports[1].perst_low);

	s = kunit_kzalloc(test, sizeof(*s), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, s);
	apple_sleep_test_apcie_children(test, s, full, ARRAY_SIZE(full));
	KUNIT_ASSERT_EQ(test, s->napcie_ports, (unsigned int)APCIE_SLEEP_PORTS_MAX);
	for (i = 0; i < ARRAY_SIZE(full_order); i++) {
		KUNIT_EXPECT_EQ(test, s->apcie_ports[i].idx, full_order[i]);
		KUNIT_EXPECT_TRUE(test, s->apcie_ports[i].enabled);
	}
}

static void apple_sleep_test_t6040_wdt_span(struct kunit *test)
{
	struct resource full = DEFINE_RES_MEM(T6040_WDT_PA, 0x4000);
	struct resource exact = DEFINE_RES_MEM(T6040_WDT_PA, T6040_WDT_SIZE);
	struct resource short_wd2 = DEFINE_RES_MEM(T6040_WDT_PA, WDT_WD2_CTL);
	struct resource wd0_only = DEFINE_RES_MEM(T6040_WDT_PA, 0x10);
	struct resource elsewhere = DEFINE_RES_MEM(0x23d2b0000ULL, 0x4000);

	KUNIT_EXPECT_EQ(test, T6040_WDT_SIZE, (size_t)0x30);
	KUNIT_EXPECT_TRUE(test, t6040_wdt_resource_ok(&full));
	KUNIT_EXPECT_TRUE(test, t6040_wdt_resource_ok(&exact));
	/* At the right address but short of WD2_CTL: rejected. */
	KUNIT_EXPECT_FALSE(test, t6040_wdt_resource_ok(&short_wd2));
	KUNIT_EXPECT_FALSE(test, t6040_wdt_resource_ok(&wd0_only));
	KUNIT_EXPECT_FALSE(test, t6040_wdt_resource_ok(&elsewhere));
}

struct apple_sleep_test_slp_ddr_saved {
	bool usb;
	unsigned int coproc;
	bool coproc_en;
	void __iomem *word;
	bool crashed;
	bool deep_once;
};

struct apple_sleep_test_slp_ddr_state {
	u32 fake_wake;
	struct apple_sleep_soc soc;
	struct apple_sleep sleep;
	struct apple_sleep_test_slp_ddr_saved saved;
};

static void apple_sleep_test_slp_ddr_restore(void *data)
{
	struct apple_sleep_test_slp_ddr_saved *saved = data;

	guard(spinlock_irqsave)(&sleep_slp_ddr_lock);
	sleep_slp_ddr_usb = saved->usb;
	sleep_slp_ddr_coproc = saved->coproc;
	sleep_slp_ddr_coproc_en = saved->coproc_en;
	sleep_slp_ddr_word = saved->word;
	sleep_slp_ddr_crashed = saved->crashed;
	sleep_slp_ddr_deep_once = saved->deep_once;
}

static void apple_sleep_test_slp_ddr_voters(struct kunit *test)
{
	struct apple_sleep_test_slp_ddr_state *st;

	st = kunit_kzalloc(test, sizeof(*st), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, st);

	scoped_guard(spinlock_irqsave, &sleep_slp_ddr_lock) {
		st->saved.usb = sleep_slp_ddr_usb;
		st->saved.coproc = sleep_slp_ddr_coproc;
		st->saved.coproc_en = sleep_slp_ddr_coproc_en;
		st->saved.word = sleep_slp_ddr_word;
		st->saved.crashed = sleep_slp_ddr_crashed;
		st->saved.deep_once = sleep_slp_ddr_deep_once;
		sleep_slp_ddr_usb = false;
		sleep_slp_ddr_coproc = 0;
		sleep_slp_ddr_coproc_en = false;
		sleep_slp_ddr_word = NULL;
		sleep_slp_ddr_crashed = false;
		sleep_slp_ddr_deep_once = false;
	}
	KUNIT_ASSERT_EQ(test,
			kunit_add_action_or_reset(test, apple_sleep_test_slp_ddr_restore,
						  &st->saved), 0);

	st->fake_wake = 0xdead0000U;
	st->sleep.soc = &st->soc;
	st->sleep.wake = (void __iomem __force *)&st->fake_wake;

	/* A coprocessor vote taken before sleep probes stays deferred until bind. */
	apple_sleep_coproc_slp_ddr(true);
	KUNIT_EXPECT_EQ(test, st->fake_wake, 0xdead0000U);

	/* A SoC without coproc_slp_ddr ignores coprocessor votes (USB still works). */
	st->soc.coproc_slp_ddr = false;
	sleep_slp_ddr_bind(&st->sleep);
	KUNIT_EXPECT_EQ(test, st->fake_wake, 0xdead0000U);

	apple_sleep_usb_slp_ddr(true);
	KUNIT_EXPECT_EQ(test, st->fake_wake, 0xdead0000U | WAKE_SLP_DDR_USB);
	apple_sleep_usb_slp_ddr(false);
	KUNIT_EXPECT_EQ(test, st->fake_wake, 0xdead0000U);

	/* A SoC with coproc_slp_ddr applies the deferred vote and preserves other bits. */
	st->soc.coproc_slp_ddr = true;
	sleep_slp_ddr_bind(&st->sleep);
	KUNIT_EXPECT_EQ(test, st->fake_wake, 0xdead0000U | WAKE_SLP_DDR_USB);

	/* Coprocessor votes are refcounted and guard against underflow. */
	apple_sleep_coproc_slp_ddr(true);
	apple_sleep_coproc_slp_ddr(false);
	KUNIT_EXPECT_EQ(test, st->fake_wake, 0xdead0000U | WAKE_SLP_DDR_USB);
	apple_sleep_coproc_slp_ddr(false);
	KUNIT_EXPECT_EQ(test, st->fake_wake, 0xdead0000U);
	apple_sleep_coproc_slp_ddr(false);
	apple_sleep_coproc_slp_ddr(true);
	KUNIT_EXPECT_EQ(test, st->fake_wake, 0xdead0000U | WAKE_SLP_DDR_USB);

	/* deep_once overrides active votes for one sleep and restores on clear. */
	sleep_slp_ddr_set_deep_once(true);
	KUNIT_EXPECT_EQ(test, st->fake_wake, 0xdead0000U);
	sleep_slp_ddr_set_deep_once(false);
	KUNIT_EXPECT_EQ(test, st->fake_wake, 0xdead0000U | WAKE_SLP_DDR_USB);

	/* A crashed unmanaged coprocessor permanently clears bit 0. */
	scoped_guard(spinlock_irqsave, &sleep_slp_ddr_lock) {
		sleep_slp_ddr_crashed = true;
		sleep_slp_ddr_write();
	}
	KUNIT_EXPECT_EQ(test, st->fake_wake, 0xdead0000U);
	apple_sleep_usb_slp_ddr(true);
	KUNIT_EXPECT_EQ(test, st->fake_wake, 0xdead0000U);

	/* Only T8112 enables coprocessor SLP_DDR votes among matched profiles. */
	for (const struct of_device_id *id = apple_sleep_of_match; id->compatible[0]; id++) {
		const struct apple_sleep_soc *soc = id->data;
		bool want = !strcmp(id->compatible, "apple,t8112-sleep");

		KUNIT_EXPECT_EQ_MSG(test, soc->coproc_slp_ddr, want, "%s", id->compatible);
	}
}

/*
 * T8103 refuses S2R entry when SEP is unbound or has no stop callback, or when
 * AOP is unbound while running (RUN=1) or has no mapped RUN control. An
 * unstarted desktop AOP (RUN=0) is allowed.
 */
static void apple_sleep_test_t8103_gates(struct kunit *test)
{
	const struct apple_sleep_soc *soc = &t8103_sleep_soc;
	u32 *fake_asc;
	struct apple_sleep *s;
	bool saw_sep = false, saw_aop = false;
	unsigned int i;

	KUNIT_EXPECT_TRUE(test, soc->strict_gate_inventory);
	KUNIT_ASSERT_EQ(test, soc->ngate_coprocs, 2u);
	for (i = 0; i < soc->ngate_coprocs; i++) {
		const struct apple_sleep_gate_coproc *g = &soc->gate_coprocs[i];

		KUNIT_ASSERT_NOT_NULL(test, g->compatible);
		KUNIT_EXPECT_TRUE(test, g->strict_unbound);
		if (!strcmp(g->compatible, "apple,sep")) {
			saw_sep = true;
		} else if (!strcmp(g->compatible, "apple,t8103-aop")) {
			KUNIT_EXPECT_TRUE(test, g->allow_unstarted);
			KUNIT_EXPECT_TRUE(test, g->explicit_run_index);
			KUNIT_EXPECT_EQ(test, g->run_index, 1);
			saw_aop = true;
		}
	}
	KUNIT_EXPECT_TRUE(test, saw_sep);
	KUNIT_EXPECT_TRUE(test, saw_aop);

	s = kunit_kzalloc(test, sizeof(*s), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, s);
	fake_asc = kunit_kzalloc(test, ASC_CPU_CONTROL + sizeof(u32), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, fake_asc);

	s->soc = soc;
	s->gate_count = 2;
	s->gate[0] = (struct apple_sleep_gate){
		.name = "sep",
		.bound = true,
		.sep = true,
		.strict_unbound = true,
	};
	s->gate[1] = (struct apple_sleep_gate){
		.name = "aop",
		.bound = true,
		.allow_unstarted = true,
		.strict_unbound = true,
	};

	/* SEP bound without registered stop callback must refuse. */
	KUNIT_EXPECT_TRUE(test, apple_sleep_gate_failed(s, false));

	/* Both SEP (with stop callback) and AOP bound must pass. */
	KUNIT_EXPECT_FALSE(test, apple_sleep_gate_failed(s, true));

	/* Unbound SEP must refuse even if a stop callback exists. */
	s->gate[0].bound = false;
	KUNIT_EXPECT_TRUE(test, apple_sleep_gate_failed(s, true));
	s->gate[0].bound = true;

	/* Unbound AOP with no RUN control mapped must refuse. */
	s->gate[1].bound = false;
	KUNIT_EXPECT_TRUE(test, apple_sleep_gate_failed(s, true));

	/* Unbound AOP that iBoot started (RUN=1) must refuse. */
	s->gate[1].asc = (void __iomem __force *)fake_asc;
	fake_asc[ASC_CPU_CONTROL / sizeof(u32)] = ASC_CPU_CONTROL_RUN;
	KUNIT_EXPECT_TRUE(test, apple_sleep_gate_failed(s, true));

	/* Unbound AOP left unstarted by iBoot (RUN=0, e.g. J274) must pass. */
	fake_asc[ASC_CPU_CONTROL / sizeof(u32)] = 0;
	KUNIT_EXPECT_FALSE(test, apple_sleep_gate_failed(s, true));
}

struct apple_sleep_test_coproc_state {
	struct apple_sleep *saved_sleep;
	struct apple_sleep_coproc saved_coprocs[SLEEP_COPROCS];
	struct apple_sleep_soc soc;
	struct apple_sleep sleep;
	struct device dummy_dev;
};

static void apple_sleep_test_coproc_restore(void *data)
{
	struct apple_sleep_test_coproc_state *st = data;

	guard(mutex)(&apple_sleep_coprocs_lock);
	apple_sleep = st->saved_sleep;
	memcpy(apple_sleep_coprocs, st->saved_coprocs, sizeof(apple_sleep_coprocs));
}

static void apple_sleep_test_coproc_lowers(struct kunit *test)
{
	struct apple_sleep_test_coproc_state *st;

	st = kunit_kzalloc(test, sizeof(*st), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, st);

	scoped_guard(mutex, &apple_sleep_coprocs_lock) {
		st->saved_sleep = apple_sleep;
		memcpy(st->saved_coprocs, apple_sleep_coprocs, sizeof(apple_sleep_coprocs));
		memset(apple_sleep_coprocs, 0, sizeof(apple_sleep_coprocs));
		st->sleep.soc = &st->soc;
		apple_sleep = &st->sleep;
	}
	KUNIT_ASSERT_EQ(test,
			kunit_add_action_or_reset(test, apple_sleep_test_coproc_restore, st), 0);

	/* Ready second-pass coprocessor (e.g. SIO) must keep its power domain up. */
	apple_sleep_coprocs[0].dev = &st->dummy_dev;
	apple_sleep_coprocs[0].ready = true;
	apple_sleep_coprocs[0].first = false;
	apple_sleep_coprocs[0].ps = T8122_PS_SIO_CPU;
	KUNIT_EXPECT_TRUE(test, apple_sleep_coproc_lowers(T8122_PS_SIO_CPU));
	KUNIT_EXPECT_FALSE(test, apple_sleep_coproc_lowers(0x218));

	/* An unready coprocessor does not block stray lowering. */
	apple_sleep_coprocs[0].ready = false;
	KUNIT_EXPECT_FALSE(test, apple_sleep_coproc_lowers(T8122_PS_SIO_CPU));

	/* A ready coprocessor without a power domain (ps == 0) never matches offset 0. */
	apple_sleep_coprocs[0].ready = true;
	apple_sleep_coprocs[0].ps = 0;
	KUNIT_EXPECT_FALSE(test, apple_sleep_coproc_lowers(0));
}

struct apple_sleep_test_quiesced_cb {
	unsigned int checks;
	unsigned int stops;
};

static int apple_sleep_test_quiesced_check(void *data)
{
	struct apple_sleep_test_quiesced_cb *cb = data;

	cb->checks++;
	return -EBUSY;
}

static int apple_sleep_test_quiesced_stop(void *data)
{
	struct apple_sleep_test_quiesced_cb *cb = data;

	cb->stops++;
	return -EIO;
}

/*
 * A coprocessor already stopped and powered down (for example runtime-suspended
 * SIO) passes readiness while skipping stray hold, last_check, last_stop, and
 * commit-time ASC MMIO.
 */
static void apple_sleep_test_coproc_quiesced(struct kunit *test)
{
	static const struct apple_sleep_ops empty_ops = {};
	struct apple_sleep_test_coproc_state *st;
	struct apple_sleep_test_quiesced_cb cb = {};
	struct apple_sleep_coproc *c;

	st = kunit_kzalloc(test, sizeof(*st), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, st);

	scoped_guard(mutex, &apple_sleep_coprocs_lock) {
		st->saved_sleep = apple_sleep;
		memcpy(st->saved_coprocs, apple_sleep_coprocs, sizeof(apple_sleep_coprocs));
		memset(apple_sleep_coprocs, 0, sizeof(apple_sleep_coprocs));
		st->soc.ops = &empty_ops;
		st->sleep.soc = &st->soc;
		apple_sleep = &st->sleep;

		/*
		 * Populate slot 0 directly (apple_sleep_coproc_register() checks EL2),
		 * using an unmapped non-NULL ASC sentinel so any MMIO touch would fault.
		 */
		c = &apple_sleep_coprocs[0];
		c->dev = &st->dummy_dev;
		c->asc = (void __iomem *)0x1000;
		c->last_check = apple_sleep_test_quiesced_check;
		c->last_stop = apple_sleep_test_quiesced_stop;
		c->data = &cb;
		c->ps = T8122_PS_SIO_CPU;
	}
	KUNIT_ASSERT_EQ(test,
			kunit_add_action_or_reset(test, apple_sleep_test_coproc_restore, st), 0);

	apple_sleep_coproc_set_quiesced(&st->dummy_dev);
	KUNIT_EXPECT_TRUE(test, c->ready);
	KUNIT_EXPECT_TRUE(test, c->stopped);
	KUNIT_EXPECT_TRUE(test, apple_sleep_coproc_stopped(&st->dummy_dev));
	KUNIT_EXPECT_FALSE(test, apple_sleep_coproc_lowers(T8122_PS_SIO_CPU));

	KUNIT_EXPECT_EQ(test, apple_sleep_coprocs_check(&st->sleep), 0);
	KUNIT_EXPECT_EQ(test, apple_sleep_coprocs_check_all(), 0);
	apple_sleep_coprocs_stop(&st->sleep, false);
	KUNIT_EXPECT_EQ(test, apple_sleep_coprocs_stop_all(), 0);
	KUNIT_EXPECT_NULL(test, apple_sleep_coprocs_stop_failed());
	KUNIT_EXPECT_EQ(test, cb.checks, 0U);
	KUNIT_EXPECT_EQ(test, cb.stops, 0U);

	/* Resuming clears both ready and stopped so the next sleep must re-arm. */
	apple_sleep_coproc_set_ready(&st->dummy_dev, false);
	KUNIT_EXPECT_FALSE(test, c->ready);
	KUNIT_EXPECT_FALSE(test, c->stopped);
	KUNIT_EXPECT_FALSE(test, apple_sleep_coproc_stopped(&st->dummy_dev));
}

/* s2idle lists fit the driver's books, have no duplicates, and exclude wake/core domains. */
static void apple_sleep_test_s2idle_safety(struct kunit *test)
{
	static const u32 core_ps[] = {
		0x110, 0x120, 0x138, 0x538, 0x540, 0x548, 0xc00,
	};
	static const u32 t8132_active_ps[] = {
		0x290, 0x2a0, 0x2e8, 0x380, 0x390,
	};
	static const u32 wake_aon[] = {
		0x90, 0xb0, 0xc0,
	};
	const struct of_device_id *id;

	for (id = apple_sleep_of_match; id->compatible[0]; id++) {
		const struct apple_sleep_soc *soc = id->data;
		int i, j;

		KUNIT_EXPECT_LE(test, soc->s2idle_ps_off.count, SLEEP_S2IDLE_PS_MAX);
		KUNIT_EXPECT_LE(test, soc->s2idle_ps_extra.count, SLEEP_S2IDLE_PS_EXTRA_MAX);
		KUNIT_EXPECT_LE(test, soc->s2idle_aon_off.count, SLEEP_S2IDLE_AON_MAX);
		KUNIT_EXPECT_LE(test, soc->s2idle_aon_auto.count, SLEEP_S2IDLE_AON_MAX);

		for (i = 0; i < soc->s2idle_ps_off.count; i++) {
			u32 off = soc->s2idle_ps_off.offset[i];

			for (j = 0; j < i; j++)
				KUNIT_EXPECT_NE(test, soc->s2idle_ps_off.offset[j], off);
			for (j = 0; j < ARRAY_SIZE(core_ps); j++)
				KUNIT_EXPECT_NE_MSG(test, off, core_ps[j],
						    "%s: core word %#x in s2idle_ps_off",
						    id->compatible, off);
		}
		for (i = 0; i < soc->s2idle_ps_extra.count; i++) {
			u32 off = soc->s2idle_ps_extra.offset[i];

			for (j = 0; j < i; j++)
				KUNIT_EXPECT_NE(test, soc->s2idle_ps_extra.offset[j], off);
			for (j = 0; j < ARRAY_SIZE(core_ps); j++)
				KUNIT_EXPECT_NE_MSG(test, off, core_ps[j],
						    "%s: core word %#x in s2idle_ps_extra",
						    id->compatible, off);
			KUNIT_EXPECT_LT(test, sleep_ps_find(soc->s2idle_ps_off.offset,
							    soc->s2idle_ps_off.count, off), 0);
			KUNIT_EXPECT_GE(test, sleep_ps_find(soc->ps_macos_off.offset,
							    soc->ps_macos_off.count, off), 0);
		}
		if (soc == &t8132_sleep_soc) {
			for (i = 0; i < ARRAY_SIZE(t8132_active_ps); i++)
				KUNIT_EXPECT_LT_MSG(test,
						    sleep_ps_find(soc->s2idle_ps_extra.offset,
								  soc->s2idle_ps_extra.count,
								  t8132_active_ps[i]),
						    0,
						    "%s: active DT word %#x in s2idle_ps_extra",
						    id->compatible, t8132_active_ps[i]);
		}
		for (i = 0; i < soc->s2idle_aon_off.count; i++) {
			u32 off = soc->s2idle_aon_off.offset[i];

			for (j = 0; j < i; j++)
				KUNIT_EXPECT_NE(test, soc->s2idle_aon_off.offset[j], off);
			for (j = 0; j < ARRAY_SIZE(wake_aon); j++)
				KUNIT_EXPECT_NE_MSG(test, off, wake_aon[j],
						    "%s: wake word %#x in s2idle_aon_off",
						    id->compatible, off);
			KUNIT_EXPECT_LT(test, sleep_ps_find(soc->s2idle_aon_auto.offset,
							    soc->s2idle_aon_auto.count, off), 0);
		}
		for (i = 0; i < soc->s2idle_aon_auto.count; i++) {
			u32 off = soc->s2idle_aon_auto.offset[i];

			for (j = 0; j < i; j++)
				KUNIT_EXPECT_NE(test, soc->s2idle_aon_auto.offset[j], off);
		}
	}
}

static void apple_sleep_test_t8132_amcc1_stop(struct kunit *test)
{
	struct apple_sleep *s;
	u8 (*amcc_mem)[0x1000];
	u32 (*mcc_mem)[4];
	unsigned int i;

	s = kunit_kzalloc(test, sizeof(*s), GFP_KERNEL);
	amcc_mem = kunit_kcalloc(test, 4, sizeof(*amcc_mem), GFP_KERNEL);
	mcc_mem = kunit_kcalloc(test, 4, sizeof(*mcc_mem), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, s);
	KUNIT_ASSERT_NOT_NULL(test, amcc_mem);
	KUNIT_ASSERT_NOT_NULL(test, mcc_mem);

	s->soc = &t8132_sleep_soc;
	for (i = 0; i < 4; i++) {
		s->amcc[i] = (__force void __iomem *)amcc_mem[i];
		s->mcc[i] = (__force void __iomem *)mcc_mem[i];
		*(u64 *)(amcc_mem[i] + T8132_AMCC_ENABLES) = GENMASK_ULL(9, 0);
		*(u64 *)(amcc_mem[i] + T8132_AMCC_STAGES) = 0x7;
		mcc_mem[i][MCC_ENABLES / 4] = 0x3f;
		mcc_mem[i][MCC_LANES / 4] = 0xf;
	}

	/* Older 2-plane/2-channel DTB leaves AMCC1 (planes 2..3, channels 2..3) untouched. */
	s->namcc_mapped = 2;
	s->nmcc_mapped = 2;
	t8132_sleep_mcc_stop(s);
	for (i = 0; i < 2; i++) {
		KUNIT_EXPECT_EQ(test, *(u64 *)(amcc_mem[i] + T8132_AMCC_ENABLES), 0ULL);
		KUNIT_EXPECT_EQ(test, *(u64 *)(amcc_mem[i] + T8132_AMCC_STAGES), 0ULL);
		KUNIT_EXPECT_EQ(test, mcc_mem[i][MCC_ENABLES / 4], 0U);
	}
	KUNIT_EXPECT_EQ(test, mcc_mem[0][MCC_LANES / 4], 0U);
	KUNIT_EXPECT_EQ(test, mcc_mem[1][MCC_LANES / 4], 0xfU);
	for (i = 2; i < 4; i++) {
		KUNIT_EXPECT_EQ(test, *(u64 *)(amcc_mem[i] + T8132_AMCC_ENABLES),
				GENMASK_ULL(9, 0));
		KUNIT_EXPECT_EQ(test, *(u64 *)(amcc_mem[i] + T8132_AMCC_STAGES), 0x7ULL);
		KUNIT_EXPECT_EQ(test, mcc_mem[i][MCC_ENABLES / 4], 0x3fU);
		KUNIT_EXPECT_EQ(test, mcc_mem[i][MCC_LANES / 4], 0xfU);
	}

	/* Updated 4-plane/4-channel DTB steps down both AMCC0 and AMCC1 planes/channels. */
	for (i = 0; i < 4; i++) {
		*(u64 *)(amcc_mem[i] + T8132_AMCC_ENABLES) = GENMASK_ULL(9, 0);
		*(u64 *)(amcc_mem[i] + T8132_AMCC_STAGES) = 0x7;
		mcc_mem[i][MCC_ENABLES / 4] = 0x3f;
		mcc_mem[i][MCC_LANES / 4] = 0xf;
	}
	s->namcc_mapped = 4;
	s->nmcc_mapped = 4;
	t8132_sleep_mcc_stop(s);
	for (i = 0; i < 4; i++) {
		KUNIT_EXPECT_EQ(test, *(u64 *)(amcc_mem[i] + T8132_AMCC_ENABLES), 0ULL);
		KUNIT_EXPECT_EQ(test, *(u64 *)(amcc_mem[i] + T8132_AMCC_STAGES), 0ULL);
		KUNIT_EXPECT_EQ(test, mcc_mem[i][MCC_ENABLES / 4], 0U);
	}
	KUNIT_EXPECT_EQ(test, mcc_mem[0][MCC_LANES / 4], 0U);
	for (i = 1; i < 4; i++)
		KUNIT_EXPECT_EQ(test, mcc_mem[i][MCC_LANES / 4], 0xfU);
}

struct apple_sleep_test_ext_wake_saved {
	struct apple_sleep *sleep;
	bool smc_woke_alone;
	int lid_closed;
	int radio_woke;
};

static void apple_sleep_test_ext_wake_restore(void *data)
{
	struct apple_sleep_test_ext_wake_saved *saved = data;

	apple_sleep = saved->sleep;
	WRITE_ONCE(sleep_smc_woke_alone, saved->smc_woke_alone);
	WRITE_ONCE(sleep_lid_closed, saved->lid_closed);
	WRITE_ONCE(sleep_radio_woke, saved->radio_woke);
	pm_suspend_clear_flags();
	WRITE_ONCE(pm_dark_wake_irq, 0);
}

static void apple_sleep_test_external_dark_wake(struct kunit *test)
{
	struct apple_sleep_test_ext_wake_saved *saved;

	saved = kunit_kzalloc(test, sizeof(*saved), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, saved);

	saved->sleep = apple_sleep;
	saved->smc_woke_alone = READ_ONCE(sleep_smc_woke_alone);
	saved->lid_closed = READ_ONCE(sleep_lid_closed);
	saved->radio_woke = READ_ONCE(sleep_radio_woke);
	KUNIT_ASSERT_EQ(test,
			kunit_add_action_or_reset(test, apple_sleep_test_ext_wake_restore,
						  saved), 0);

	apple_sleep = NULL;
	apple_sleep_reset_wake_state();
	pm_suspend_clear_flags();
	WRITE_ONCE(pm_dark_wake_irq, 0);

	/* Without smc_woke_alone, standalone-driver dark wake hooks stay no-ops. */
	apple_sleep_lid_closed_wake(42);
	KUNIT_EXPECT_FALSE(test, pm_dark_wake());
	apple_sleep_port_wake(true, 42);
	KUNIT_EXPECT_FALSE(test, pm_dark_wake());

	/* With smc_woke_alone set, closed-lid port and lid-closed wakes mark dark wake. */
	apple_sleep_set_smc_woke_alone(true);
	apple_sleep_port_wake(false, 42);
	KUNIT_EXPECT_FALSE(test, pm_dark_wake());
	apple_sleep_port_wake(true, 42);
	KUNIT_EXPECT_TRUE(test, pm_dark_wake());
	KUNIT_EXPECT_EQ(test, READ_ONCE(pm_dark_wake_irq), 42U);

	pm_suspend_clear_flags();
	WRITE_ONCE(pm_dark_wake_irq, 0);
	apple_sleep_lid_closed_wake(55);
	KUNIT_EXPECT_TRUE(test, pm_dark_wake());
	KUNIT_EXPECT_EQ(test, READ_ONCE(pm_dark_wake_irq), 55U);

	/* Reset clears external smc_woke_alone alongside lid and radio wake state. */
	apple_sleep_lid_at_wake(true);
	apple_sleep_radio_at_wake(true);
	apple_sleep_reset_wake_state();
	KUNIT_EXPECT_EQ(test, apple_sleep_lid_closed_at_wake(), -ENODATA);
	KUNIT_EXPECT_EQ(test, apple_sleep_radio_woke(), -ENODATA);
	pm_suspend_clear_flags();
	WRITE_ONCE(pm_dark_wake_irq, 0);
	apple_sleep_port_wake(true, 66);
	KUNIT_EXPECT_FALSE(test, pm_dark_wake());
}

/*
 * A coprocessor explicitly disabled in a board DT (such as internal panel dcp
 * or laptop trackpad mtp on a desktop Mac) does not fail or warn as unbound,
 * while strict_unbound and fail-closed must_stop gates still refuse.
 */
static void apple_sleep_test_disabled_gate(struct kunit *test)
{
	struct apple_sleep_soc soc = {
		.strict_gate_inventory = true,
	};
	struct apple_sleep *s;

	s = kunit_kzalloc(test, sizeof(*s), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, s);
	s->soc = &soc;
	s->gate_count = 1;

	/* Disabled non-strict gate that is not running passes cleanly. */
	s->gate[0] = (struct apple_sleep_gate){
		.name = "mtp",
		.bound = false,
		.disabled = true,
	};
	KUNIT_EXPECT_FALSE(test, apple_sleep_gate_failed(s, true));

	/* Enabled unbound gate still fails under strict_gate_inventory. */
	s->gate[0].disabled = false;
	KUNIT_EXPECT_TRUE(test, apple_sleep_gate_failed(s, true));

	/* Disabled strict_unbound gate still refuses. */
	s->gate[0].disabled = true;
	s->gate[0].strict_unbound = true;
	KUNIT_EXPECT_TRUE(test, apple_sleep_gate_failed(s, true));

	/* Disabled must_stop gate under gate_fail_closed with unread state still refuses. */
	soc.gate_fail_closed = true;
	s->gate[0].strict_unbound = false;
	s->gate[0].must_stop = true;
	KUNIT_EXPECT_TRUE(test, apple_sleep_gate_failed(s, true));
}

/*
 * T8152 has 12 cores across two hardware complexes (EACC 0..5, PACC0 6..11)
 * whose P (Aff2=1) and M (Aff2=4) cores share Aff1=1 and Aff0=0..5.
 */
static void apple_sleep_test_t8152_topology(struct kunit *test)
{
	static const u64 mpidrs[] = {
		0x00000, 0x00001, 0x00002, 0x00003, 0x00004, 0x00005,
		0x10100, 0x10101, 0x40102, 0x40103, 0x40104, 0x40105,
	};
	struct apple_sleep s = { .soc = &t8152_sleep_soc };
	u32 seen = 0;

	for (unsigned int i = 0; i < ARRAY_SIZE(mpidrs); i++) {
		unsigned int cluster = sleep_cpu_cluster(&s, mpidrs[i]);
		unsigned int core = sleep_cpu_core(mpidrs[i]);
		u32 bit = sleep_cpu_start_bit(&s, mpidrs[i]);

		KUNIT_EXPECT_EQ(test, cluster, i < 6 ? 0U : 1U);
		KUNIT_EXPECT_EQ(test, core, i % 6);
		KUNIT_EXPECT_EQ(test, bit, BIT(i));
		KUNIT_EXPECT_EQ(test, seen & bit, 0U);
		seen |= bit;
	}
	KUNIT_EXPECT_EQ(test, seen, (u32)GENMASK(11, 0));
}

/* A small ADT, written node by node: each node's properties, then its children. */
struct apple_sleep_test_adt {
	struct kunit *test;
	u8 buf[2048];
	size_t len;
};

static void apple_sleep_test_adt_node(struct apple_sleep_test_adt *a, u32 nprops, u32 nchildren)
{
	KUNIT_ASSERT_LE(a->test, APPLE_ADT_HEADER_SIZE, sizeof(a->buf) - a->len);
	put_unaligned_le32(nprops, a->buf + a->len);
	put_unaligned_le32(nchildren, a->buf + a->len + 4);
	a->len += APPLE_ADT_HEADER_SIZE;
}

static void apple_sleep_test_adt_prop(struct apple_sleep_test_adt *a, const char *name,
				      const void *val, u32 len)
{
	size_t aligned = ALIGN((size_t)len, APPLE_ADT_ALIGN);

	KUNIT_ASSERT_LE(a->test, aligned, sizeof(a->buf) - APPLE_ADT_PROP_HDR_SIZE);
	KUNIT_ASSERT_LE(a->test, APPLE_ADT_PROP_HDR_SIZE + aligned, sizeof(a->buf) - a->len);
	strscpy((char *)a->buf + a->len, name, APPLE_ADT_PROP_NAME_SIZE);
	put_unaligned_le32(len, a->buf + a->len + APPLE_ADT_PROP_NAME_SIZE);
	a->len += APPLE_ADT_PROP_HDR_SIZE;
	memcpy(a->buf + a->len, val, len);
	a->len += aligned;
}

static void apple_sleep_test_adt_u32(struct apple_sleep_test_adt *a, const char *name, u32 v)
{
	__le32 le = cpu_to_le32(v);

	apple_sleep_test_adt_prop(a, name, &le, sizeof(le));
}

static void apple_sleep_test_adt_name(struct apple_sleep_test_adt *a, const char *name)
{
	apple_sleep_test_adt_prop(a, "name", name, strlen(name) + 1);
}

/*
 * J773g's layout: /arm-io maps 0 to 0x200000000, and pmgr reg[0] and reg[1] are "ps" and
 * "ps-aon". A sibling with a child of its own comes first, and pmgr's name is the second.
 */
static void apple_sleep_test_adt_build(struct apple_sleep_test_adt *a, const __le32 *ps_regs,
				       u32 ps_len)
{
	static const __le64 ranges[] = {
		cpu_to_le64(0x0), cpu_to_le64(0x200000000), cpu_to_le64(0x3a0000000),
	};
	static const __le64 reg[] = {
		cpu_to_le64(0x180700000), cpu_to_le64(0xcc000),
		cpu_to_le64(0x188280000), cpu_to_le64(0x80000),
	};

	a->len = 0;
	apple_sleep_test_adt_node(a, 3, 2);
	apple_sleep_test_adt_name(a, "device-tree");
	apple_sleep_test_adt_u32(a, "#address-cells", 2);
	apple_sleep_test_adt_u32(a, "#size-cells", 2);
	apple_sleep_test_adt_node(a, 1, 1);
	apple_sleep_test_adt_name(a, "cpus");
	apple_sleep_test_adt_node(a, 2, 0);
	apple_sleep_test_adt_name(a, "pmgr");
	apple_sleep_test_adt_prop(a, "ps-regs", ps_regs, ps_len);
	apple_sleep_test_adt_node(a, 4, 2);
	apple_sleep_test_adt_name(a, "arm-io");
	apple_sleep_test_adt_u32(a, "#address-cells", 2);
	apple_sleep_test_adt_u32(a, "#size-cells", 2);
	apple_sleep_test_adt_prop(a, "ranges", ranges, sizeof(ranges));
	apple_sleep_test_adt_node(a, 1, 0);
	apple_sleep_test_adt_name(a, "pmgr-child");
	apple_sleep_test_adt_node(a, 4, 0);
	apple_sleep_test_adt_prop(a, "compatible", "pmgr1,t8132", sizeof("pmgr1,t8132"));
	apple_sleep_test_adt_name(a, "pmgr");
	apple_sleep_test_adt_prop(a, "reg", reg, sizeof(reg));
	apple_sleep_test_adt_prop(a, "ps-regs", ps_regs, ps_len);
}

/* Every marked word, as an offset into the "ps" or "ps-aon" mapping that holds it */
static void apple_sleep_test_adt_ps(struct kunit *test)
{
	static const __le32 ps_regs[] = {
		/* reg 0 at 0x0: bits 0, 2, 31; at 0x10000: bit 0 */
		cpu_to_le32(0), cpu_to_le32(0x0), cpu_to_le32(0x80000005),
		cpu_to_le32(0), cpu_to_le32(0x10000), cpu_to_le32(0x1),
		/* reg 1 at 0x58: bits 0, 1; at 0x4000 the ADT leaves to firmware */
		cpu_to_le32(1), cpu_to_le32(0x58), cpu_to_le32(0x3),
		cpu_to_le32(1), cpu_to_le32(0x4000), cpu_to_le32(0x0),
	};
	static const __le32 dup[] = {
		cpu_to_le32(0), cpu_to_le32(0x0), cpu_to_le32(0x2),
		cpu_to_le32(0), cpu_to_le32(0x8), cpu_to_le32(0x1),
	};
	static const __le32 bad_reg[] = { cpu_to_le32(2), cpu_to_le32(0x0), cpu_to_le32(0x1) };
	struct resource res[] = {
		DEFINE_RES_MEM(0x380700000, 0x18000),
		DEFINE_RES_MEM(0x388280000, 0x10000),
	};
	struct apple_sleep_test_adt *a;
	unsigned int count[2];
	u32 ps[8], aon[8];
	u32 *words[] = { ps, aon };
	u32 *none[2] = {};

	a = kunit_kzalloc(test, sizeof(*a), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, a);
	a->test = test;

	apple_sleep_test_adt_build(a, ps_regs, sizeof(ps_regs));
	KUNIT_ASSERT_EQ(test, sleep_adt_ps_words(a->buf, a->len, res, 2, none, count), 0);
	KUNIT_EXPECT_EQ(test, count[0], 4U);
	KUNIT_EXPECT_EQ(test, count[1], 2U);
	KUNIT_ASSERT_EQ(test, sleep_adt_ps_words(a->buf, a->len, res, 2, words, count), 0);
	KUNIT_EXPECT_EQ(test, ps[0], 0x0U);
	KUNIT_EXPECT_EQ(test, ps[1], 0x10U);
	KUNIT_EXPECT_EQ(test, ps[2], 0xf8U);
	KUNIT_EXPECT_EQ(test, ps[3], 0x10000U);
	KUNIT_EXPECT_EQ(test, aon[0], 0x58U);
	KUNIT_EXPECT_EQ(test, aon[1], 0x60U);

	/* Each cut short of the last property's value */
	KUNIT_EXPECT_EQ(test, sleep_adt_ps_words(a->buf, a->len - 4, res, 2, none, count),
			-EINVAL);
	KUNIT_EXPECT_EQ(test, sleep_adt_ps_words(a->buf, 4, res, 2, none, count), -EINVAL);

	/* A marked word outside both mappings */
	res[1].end = res[1].start + 0x5f;
	KUNIT_EXPECT_EQ(test, sleep_adt_ps_words(a->buf, a->len, res, 2, none, count), -ERANGE);
	res[1].end = res[1].start + 0xffff;

	/* 0x8 marked twice */
	apple_sleep_test_adt_build(a, dup, sizeof(dup));
	KUNIT_EXPECT_EQ(test, sleep_adt_ps_words(a->buf, a->len, res, 2, words, count), -EEXIST);

	/* A reg index past pmgr's reg */
	apple_sleep_test_adt_build(a, bad_reg, sizeof(bad_reg));
	KUNIT_EXPECT_EQ(test, sleep_adt_ps_words(a->buf, a->len, res, 2, none, count), -EINVAL);
}

/* The SoCs whose full lists are the ADT's leave those tables empty. */
static void apple_sleep_test_adt_profiles(struct kunit *test)
{
	KUNIT_EXPECT_TRUE(test, t8132_sleep_soc.ps_adt);
	KUNIT_EXPECT_EQ(test, t8132_sleep_soc.ps_all.count, 0U);
	KUNIT_EXPECT_EQ(test, t8132_sleep_soc.ps_aon_all.count, 0U);
	KUNIT_EXPECT_TRUE(test, t8122_sleep_soc.ps_adt);
	KUNIT_EXPECT_GT(test, t8122_sleep_soc.ps_all.count, 0U);
	KUNIT_EXPECT_EQ(test, t8122_sleep_soc.ps_aon_all.count, 0U);
}

/* Indices in the ADT /arm-io/pmgr reg property, in firmware bus addresses. */
static const u8 t6031_adt_bank_index[] = { 0, 1, 2, 54 };
#define T6031_ADT_BANKS		ARRAY_SIZE(t6031_adt_bank_index)
#define T6031_ADT_REG_ENTRY	(2 * sizeof(u64))

static int t6031_adt_banks(const void *reg, size_t len, struct range out[T6031_ADT_BANKS])
{
	struct range banks[T6031_ADT_BANKS];
	unsigned int i, j;

	if (!reg || !out || !len || len % T6031_ADT_REG_ENTRY)
		return -EINVAL;
	for (i = 0; i < T6031_ADT_BANKS; i++) {
		size_t index = t6031_adt_bank_index[i];
		const u8 *entry;
		u64 size;

		if (index >= len / T6031_ADT_REG_ENTRY)
			return -ERANGE;
		entry = reg + index * T6031_ADT_REG_ENTRY;
		banks[i].start = get_unaligned_le64(entry);
		size = get_unaligned_le64(entry + sizeof(u64));
		if (!size || !IS_ALIGNED(size | banks[i].start, sizeof(u32)) ||
		    check_add_overflow(banks[i].start, size - 1, &banks[i].end))
			return -EINVAL;
		for (j = 0; j < i; j++)
			if (range_overlaps(&banks[i], &banks[j]))
				return -EINVAL;
	}
	memcpy(out, banks, sizeof(banks));
	return 0;
}

/* Each mask marks 32 words, eight bytes apart, starting at its offset. */
static bool t6031_adt_ps_overlap(u32 a, u32 mask_a, u32 b, u32 mask_b)
{
	u32 delta;

	if (a > b) {
		swap(a, b);
		swap(mask_a, mask_b);
	}
	delta = b - a;
	if (delta % SLEEP_ADT_PS_STRIDE || delta / SLEEP_ADT_PS_STRIDE >= 32)
		return false;
	return (mask_a >> (delta / SLEEP_ADT_PS_STRIDE)) & mask_b;
}

/* Decode ps-regs against the inclusive windows returned by t6031_adt_banks(). */
static int t6031_adt_ps_count(const void *ps, size_t len,
			      const struct range banks[T6031_ADT_BANKS],
			      u32 out[T6031_ADT_BANKS])
{
	u32 count[T6031_ADT_BANKS] = {};
	size_t i, j;

	if (!ps || !banks || !out || !len || len % SLEEP_ADT_PS_TRIPLE)
		return -EINVAL;
	for (i = 0; i < len; i += SLEEP_ADT_PS_TRIPLE) {
		u32 index = get_unaligned_le32(ps + i);
		u32 offset = get_unaligned_le32(ps + i + 4);
		u32 mask = get_unaligned_le32(ps + i + 8);
		u64 last_byte;
		unsigned int bank;

		for (bank = 0; bank < T6031_ADT_BANKS; bank++)
			if (t6031_adt_bank_index[bank] == index)
				break;
		if (bank == T6031_ADT_BANKS)
			return -ERANGE;
		if (!IS_ALIGNED(offset, sizeof(u32)))
			return -EINVAL;
		if (banks[bank].end < banks[bank].start)
			return -EINVAL;
		if (!mask)
			continue;

		last_byte = (u64)offset + (u64)__fls(mask) * SLEEP_ADT_PS_STRIDE +
			    sizeof(u32) - 1;
		if (last_byte > banks[bank].end - banks[bank].start)
			return -ERANGE;

		/* Check earlier triples in this bank, including shifted masks. */
		for (j = 0; j < i; j += SLEEP_ADT_PS_TRIPLE) {
			if (get_unaligned_le32(ps + j) != index)
				continue;
			if (t6031_adt_ps_overlap(offset, mask, get_unaligned_le32(ps + j + 4),
						 get_unaligned_le32(ps + j + 8)))
				return -EEXIST;
		}
		count[bank] += hweight32(mask);
	}
	memcpy(out, count, sizeof(count));
	return 0;
}

/* Little-endian ADT wire format, including the terminating NUL in name. */
struct t6031_adt_wake_source {
	__le32 id;
	char name[32];
} __packed;

/*
 * Return the number of sources and borrow each name from the property.
 * Validate the whole property before publishing names or the ID bitmap.
 */
static int t6031_adt_wake_sources(const void *data, size_t len,
				  struct apple_sleep_wake_name *names,
				  size_t capacity, u32 out[T6031_WAKE_WORDS])
{
	const struct t6031_adt_wake_source *src = data;
	u32 ids[T6031_WAKE_WORDS] = {};
	size_t n = len / sizeof(*src);
	unsigned int i;

	if (!src || !names || !out || !len || len % sizeof(*src))
		return -EINVAL;
	if (n > capacity || n > T6031_WAKE_LAST_ID + 1)
		return -E2BIG;
	for (i = 0; i < n; i++) {
		u32 id = get_unaligned_le32(&src[i].id);

		if (id > T6031_WAKE_LAST_ID)
			return -ERANGE;
		if (!src[i].name[0] || !memchr(src[i].name, 0, sizeof(src[i].name)))
			return -EINVAL;
		if (ids[id / 32] & BIT(id % 32))
			return -EEXIST;
		ids[id / 32] |= BIT(id % 32);
	}

	for (i = 0; i < n; i++) {
		names[i].id = get_unaligned_le32(&src[i].id);
		names[i].name = src[i].name;
	}
	memcpy(out, ids, sizeof(ids));
	return n;
}

static void apple_sleep_test_t6031_profile(struct kunit *test)
{
	const struct apple_sleep_soc *soc = &t6031_sleep_soc;
	struct property compat = {
		.name = "compatible",
		.value = "apple,t6031-sleep",
		.length = sizeof("apple,t6031-sleep"),
	};
	struct device_node node = { .properties = &compat };
	const struct of_device_id *match;
	struct apple_sleep_soc *copy;
	struct apple_sleep *s;

	match = of_match_node(apple_sleep_of_match, &node);
	KUNIT_ASSERT_NOT_NULL(test, match);
	KUNIT_ASSERT_PTR_EQ(test, match->data, soc);

	s = kunit_kzalloc(test, sizeof(*s), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, s);
	s->dev = kunit_device_register(test, "t6031-sleep");
	KUNIT_ASSERT_NOT_ERR_OR_NULL(test, s->dev);
	s->soc = soc;
	KUNIT_ASSERT_NOT_NULL(test, soc->unavailable_reason);
	KUNIT_EXPECT_EQ(test, apple_sleep_profile_check(s), -EOPNOTSUPP);
	KUNIT_EXPECT_NULL(test, soc->ops);
	KUNIT_EXPECT_NULL(test, soc->regions);
	KUNIT_EXPECT_NULL(test, soc->smc_policy);
	KUNIT_EXPECT_FALSE(test, soc->early_context);
	KUNIT_EXPECT_FALSE(test, soc->ps_adt);
	KUNIT_EXPECT_EQ(test, soc->ps_all.count, 0U);
	KUNIT_EXPECT_EQ(test, soc->ps_aon_all.count, 0U);
	KUNIT_EXPECT_EQ(test, soc->ngate_coprocs, 0U);
	KUNIT_EXPECT_EQ(test, soc->ngate_off, 0U);
	KUNIT_EXPECT_EQ(test, soc->nstray, 0U);
	KUNIT_EXPECT_EQ(test, soc->nmcc, 0U);
	KUNIT_EXPECT_EQ(test, soc->namcc, 8U);
	KUNIT_EXPECT_LE(test, soc->namcc, ARRAY_SIZE(s->amcc));
	KUNIT_EXPECT_EQ(test, soc->ndisp, 5U);
	KUNIT_EXPECT_LE(test, soc->ndisp, ARRAY_SIZE(s->display));
	KUNIT_EXPECT_EQ(test, soc->cpu_count, 16U);
	KUNIT_EXPECT_EQ(test, soc->cpu_clusters, 3U);
	KUNIT_EXPECT_LE(test, soc->cpu_clusters, SLEEP_CPU_CLUSTERS_MAX);
	KUNIT_EXPECT_EQ(test, soc->wake_words, 9U);
	KUNIT_EXPECT_LE(test, soc->wake_words, ARRAY_SIZE(s->wake_armed));

	copy = kunit_kmalloc(test, sizeof(*copy), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, copy);
	*copy = *soc;
	copy->ops = t6030_sleep_soc.ops;
	KUNIT_EXPECT_EQ(test, apple_sleep_profile_validate(copy), -EOPNOTSUPP);

	*copy = *soc;
	copy->unavailable_reason = NULL;
	KUNIT_EXPECT_EQ(test, apple_sleep_profile_validate(copy), -EINVAL);
}

static u64 j516c_pmgr_pa(unsigned int bank);

static void apple_sleep_test_t6031_cpu_bits(struct kunit *test)
{
	/* PMGR clusters records: low half is the width, high half the first bit. */
	static const u32 clusters[] = { 4, 0x00040006, 0x000a0006 };
	static const u8 spaced[] = { 0, 6, 12 };
	static const u64 mpidr[] = { 0, 0x10100, 0x10200 };
	const u8 *maps[] = { t6031_sleep_soc.cpu_start_first_bit, spaced, NULL };
	const u32 expected[] = { GENMASK(15, 0), GENMASK(17, 6) | GENMASK(3, 0), GENMASK(13, 0) };
	struct apple_sleep_soc *soc;
	struct apple_sleep *s;
	unsigned int m, c, i;

	s = kunit_kzalloc(test, sizeof(*s), GFP_KERNEL);
	soc = kunit_kmalloc(test, sizeof(*soc), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, s);
	KUNIT_ASSERT_NOT_NULL(test, soc);
	*soc = t6031_sleep_soc;
	s->soc = soc;
	KUNIT_ASSERT_EQ(test, soc->cpu_clusters, ARRAY_SIZE(clusters));
	KUNIT_ASSERT_NOT_NULL(test, t6031_sleep_soc.cpu_start_first_bit);
	KUNIT_EXPECT_EQ(test, T6031_CPU_START_PA, j516c_pmgr_pa(0) + 0x88000);
	KUNIT_EXPECT_EQ(test, T6031_CPU_START_SIZE, (u32)(CPU_START_SNAP_WORDS * sizeof(u32)));
	KUNIT_EXPECT_EQ(test, t6031_sleep_soc.cpu_start_stride, 0U);
	soc->cpu_start_stride = 4;
	for (m = 0; m < ARRAY_SIZE(maps); m++) {
		u32 used = 0, duplicates = 0;

		soc->cpu_start_first_bit = maps[m];
		for (c = 0; c < ARRAY_SIZE(clusters); c++) {
			u32 width = clusters[c] & U16_MAX;
			u32 first = clusters[c] >> 16;

			if (!m)
				KUNIT_EXPECT_EQ(test, soc->cpu_start_first_bit[c], first);
			for (i = 0; i < width; i++) {
				u64 cpu = mpidr[c] + i;
				u32 bit = sleep_cpu_start_bit(s, cpu);

				KUNIT_EXPECT_TRUE(test, soc->cpu_valid(cpu));
				KUNIT_EXPECT_EQ(test, hweight32(bit), 1U);
				if (!m)
					KUNIT_EXPECT_EQ(test, bit, BIT(first + i));
				duplicates |= used & bit;
				used |= bit;
			}
			KUNIT_EXPECT_FALSE(test, soc->cpu_valid(mpidr[c] + width));
		}
		KUNIT_EXPECT_EQ(test, used, expected[m]);
		KUNIT_EXPECT_EQ(test, duplicates, maps[m] ? 0U : (u32)GENMASK(9, 8));
	}
	KUNIT_EXPECT_FALSE(test, soc->cpu_valid(0x10300));
	KUNIT_EXPECT_FALSE(test, soc->cpu_valid(0x100));
	KUNIT_EXPECT_FALSE(test, soc->cpu_valid(0x200));
	KUNIT_EXPECT_FALSE(test, soc->cpu_valid(0x10000));
	KUNIT_EXPECT_FALSE(test, soc->cpu_valid(BIT_ULL(32)));
	KUNIT_EXPECT_FALSE(test, soc->cpu_valid(BIT_ULL(32) | 0x10100));
	KUNIT_EXPECT_FALSE(test, soc->cpu_valid(BIT_ULL(32) | 0x10200));
	KUNIT_EXPECT_EQ(test, sleep_cpu_start_bit(s, 0x10104), sleep_cpu_start_bit(s, 0x10200));
	KUNIT_EXPECT_EQ(test, sleep_cpu_start_bit(s, 0x10105), sleep_cpu_start_bit(s, 0x10201));

	/* Without a table or stride, sleep_cpu_start_bit() yields no bit. */
	soc->cpu_start_first_bit = NULL;
	soc->cpu_start_stride = 0;
	KUNIT_EXPECT_EQ(test, sleep_cpu_start_bit(s, 0), 0U);
	KUNIT_EXPECT_EQ(test, sleep_cpu_start_bit(s, 0x10100), 0U);
	KUNIT_EXPECT_EQ(test, sleep_cpu_start_bit(s, 0x10205), 0U);
}

static void apple_sleep_test_cpu_start_snapshot(struct kunit *test)
{
	struct apple_sleep *s = kunit_kzalloc(test, sizeof(*s), GFP_KERNEL);
	struct apple_sleep_soc *soc = kunit_kmalloc(test, sizeof(*soc), GFP_KERNEL);
	__le32 regs[CPU_START_SNAP_WORDS];
	u32 out[CPU_START_SNAP_WORDS];
	const struct of_device_id *id;
	unsigned int i;

	KUNIT_ASSERT_NOT_NULL(test, s);
	KUNIT_ASSERT_NOT_NULL(test, soc);
	for (i = 0; i < ARRAY_SIZE(regs); i++)
		regs[i] = cpu_to_le32(100 + i);
	s->cpu_start = (__force void __iomem *)regs;
	for (id = apple_sleep_of_match; id->compatible[0]; id++) {
		s->soc = id->data;
		KUNIT_EXPECT_EQ_MSG(test, s->soc->cpu_start_trace_c2,
				    s->soc == &t6031_sleep_soc, "%s", id->compatible);
		if (s->soc->cpu_start_trace_c2)
			KUNIT_EXPECT_GE_MSG(test, s->soc->cpu_clusters, 3U, "%s", id->compatible);
		memset(out, 0xa5, sizeof(out));
		sleep_cpu_start_words(s, out);
		for (i = 0; i < 4; i++)
			KUNIT_EXPECT_EQ_MSG(test, out[i], 100 + i, "%s[%u]", id->compatible, i);
		KUNIT_EXPECT_EQ_MSG(test, out[4], s->soc == &t6031_sleep_soc ? 104U : 0U,
				    "%s", id->compatible);
	}

	/* Declared cluster bounds cap C2 and C1; unspecified zero keeps legacy C0/C1. */
	*soc = t6031_sleep_soc;
	s->soc = soc;
	soc->cpu_clusters = 2;
	memset(out, 0xa5, sizeof(out));
	sleep_cpu_start_words(s, out);
	for (i = 0; i < 4; i++)
		KUNIT_EXPECT_EQ(test, out[i], 100 + i);
	KUNIT_EXPECT_EQ(test, out[4], 0U);

	soc->cpu_clusters = 1;
	memset(out, 0xa5, sizeof(out));
	sleep_cpu_start_words(s, out);
	for (i = 0; i < 3; i++)
		KUNIT_EXPECT_EQ(test, out[i], 100 + i);
	KUNIT_EXPECT_EQ(test, out[3], 0U);
	KUNIT_EXPECT_EQ(test, out[4], 0U);

	soc->cpu_clusters = 0;
	soc->cpu_start_trace_c2 = false;
	memset(out, 0xa5, sizeof(out));
	sleep_cpu_start_words(s, out);
	for (i = 0; i < 4; i++)
		KUNIT_EXPECT_EQ(test, out[i], 100 + i);
	KUNIT_EXPECT_EQ(test, out[4], 0U);

	soc->cpu_start_trace_c2 = true;
	memset(out, 0xa5, sizeof(out));
	sleep_cpu_start_words(s, out);
	for (i = 0; i < 4; i++)
		KUNIT_EXPECT_EQ(test, out[i], 100 + i);
	KUNIT_EXPECT_EQ(test, out[4], 0U);
}

static void apple_sleep_test_t6030_inventory(struct kunit *test)
{
	static const u64 mpidr[] = { 0x00000, 0x00005, 0x10100, 0x10105 };
	static const u32 bit[] = { BIT(0), BIT(5), BIT(6), BIT(11) };
	const struct apple_sleep_soc *soc = &t6030_sleep_soc;
	struct apple_sleep *s = kunit_kzalloc(test, sizeof(*s), GFP_KERNEL);
	unsigned int i;

	KUNIT_ASSERT_NOT_NULL(test, s);
	KUNIT_EXPECT_NULL(test, soc->unavailable_reason);
	KUNIT_EXPECT_EQ(test, apple_sleep_profile_validate(soc), 0);
	KUNIT_ASSERT_PTR_EQ(test, soc->ops, &t6030_sleep_ops);
	KUNIT_EXPECT_PTR_EQ(test, soc->ops->map_regs, &t6030_sleep_map_regs);
	KUNIT_EXPECT_PTR_EQ(test, soc->ops->commit_regs, &t6030_sleep_commit_regs);
	KUNIT_EXPECT_PTR_EQ(test, soc->smc_policy, &t6030_smc_policy);
	KUNIT_EXPECT_TRUE(test, soc->early_context);
	KUNIT_EXPECT_NULL(test, soc->cpu_start_first_bit);
	KUNIT_EXPECT_EQ(test, soc->cpu_clusters, 2U);
	KUNIT_EXPECT_EQ(test, soc->cpu_cores_per_cluster, 6U);
	KUNIT_EXPECT_EQ(test, soc->cpu_start_stride, 6U);
	KUNIT_EXPECT_FALSE(test, soc->cpu_start_trace_c2);
	KUNIT_EXPECT_TRUE(test, soc->cpu_start_every_cluster);
	KUNIT_EXPECT_EQ(test, soc->ndisp, 3U);
	KUNIT_EXPECT_PTR_EQ(test, soc->ps_all.offset, &t6030_ps_all[0]);
	KUNIT_EXPECT_EQ(test, soc->ps_all.count, 144U);
	KUNIT_EXPECT_PTR_EQ(test, soc->ps_aon_all.offset, &t6030_ps_aon_all[0]);
	KUNIT_EXPECT_EQ(test, soc->ps_aon_all.count, 20U);
	KUNIT_EXPECT_EQ(test, soc->nwake_names, 23U);
	KUNIT_EXPECT_EQ(test, soc->wake_words, 7U);
	KUNIT_EXPECT_EQ(test, soc->wake_mask, 0x08U);
	KUNIT_EXPECT_EQ(test, soc->wake_status, 0x24U);

	s->soc = soc;
	for (i = 0; i < ARRAY_SIZE(mpidr); i++)
		KUNIT_EXPECT_EQ(test, sleep_cpu_start_bit(s, mpidr[i]), bit[i]);
}

static void apple_sleep_test_t6031_wdt_isolation(struct kunit *test)
{
	struct apple_sleep_soc *copy = kunit_kmalloc(test, sizeof(*copy), GFP_KERNEL);

	KUNIT_ASSERT_NOT_NULL(test, copy);
	KUNIT_EXPECT_FALSE(test, apple_sleep_soc_owns_wdt(NULL, false));

	/* T6031 must not claim watchdog handoff, even for its matching WD2 timer. */
	KUNIT_EXPECT_FALSE(test, t6031_sleep_soc.wdt_wd1);
	KUNIT_EXPECT_FALSE(test, apple_sleep_soc_owns_wdt(&t6031_sleep_soc, false));
	KUNIT_EXPECT_FALSE(test, apple_sleep_soc_owns_wdt(&t6031_sleep_soc, true));

	/* Clearing the refusal reason without ops still fails eligibility. */
	*copy = t6031_sleep_soc;
	copy->unavailable_reason = NULL;
	KUNIT_EXPECT_FALSE(test, apple_sleep_soc_owns_wdt(copy, false));

	/* Valid ops with an unavailable reason must also be excluded. */
	*copy = t6030_sleep_soc;
	copy->unavailable_reason = t6031_sleep_soc.unavailable_reason;
	KUNIT_EXPECT_FALSE(test, apple_sleep_soc_owns_wdt(copy, copy->wdt_wd1));

	/* Qualified T6030 control matches only its configured timer. */
	KUNIT_EXPECT_TRUE(test, apple_sleep_soc_owns_wdt(&t6030_sleep_soc,
							 t6030_sleep_soc.wdt_wd1));
	KUNIT_EXPECT_FALSE(test, apple_sleep_soc_owns_wdt(&t6030_sleep_soc,
							  !t6030_sleep_soc.wdt_wd1));
}

/* J516c 26B123 /arm-io/pmgr reg, retaining the banks and register windows under test. */
static const __le64 j516c_reg[60][2] = {
	[0] = { cpu_to_le64(0x92800000), cpu_to_le64(0x1e0000) },
	[1] = { cpu_to_le64(0xa0280000), cpu_to_le64(0x68000) },
	[2] = { cpu_to_le64(0x92280000), cpu_to_le64(0x54000) },
	[3] = { cpu_to_le64(0x90000000), cpu_to_le64(0x80000) },
	[5] = { cpu_to_le64(0xa0004000), cpu_to_le64(0x54) },
	[38] = { cpu_to_le64(0x92828000), cpu_to_le64(0x4000) },
	[43] = { cpu_to_le64(0x928e0000), cpu_to_le64(0x4000) },
	[44] = { cpu_to_le64(0x92818000), cpu_to_le64(0x4000) },
	[48] = { cpu_to_le64(0x90200000), cpu_to_le64(0x8000) },
	[54] = { cpu_to_le64(0x208e80000), cpu_to_le64(0x30000) },
	[55] = { cpu_to_le64(0xa05c0000), cpu_to_le64(0x14000) },
	[57] = { cpu_to_le64(0x9020c000), cpu_to_le64(0x4000) },
};

/* The J516c /arm-io ranges property translates bus address zero to 0x200000000. */
static u64 j516c_pmgr_pa(unsigned int bank)
{
	return 0x200000000ULL + le64_to_cpu(j516c_reg[bank][0]);
}

/* The complete ps-regs property on the same firmware. */
static const __le32 j516c_ps[][3] = {
	{ cpu_to_le32(0), cpu_to_le32(0x0), cpu_to_le32(0x1fffcf) },
	{ cpu_to_le32(0), cpu_to_le32(0x100), cpu_to_le32(0x55557fff) },
	{ cpu_to_le32(0), cpu_to_le32(0x200), cpu_to_le32(0x55555555) },
	{ cpu_to_le32(0), cpu_to_le32(0x300), cpu_to_le32(0x55555555) },
	{ cpu_to_le32(0), cpu_to_le32(0x400), cpu_to_le32(0xfffffffd) },
	{ cpu_to_le32(0), cpu_to_le32(0x500), cpu_to_le32(0x7f81783) },
	{ cpu_to_le32(0), cpu_to_le32(0x600), cpu_to_le32(0x4080) },
	{ cpu_to_le32(1), cpu_to_le32(0x0), cpu_to_le32(0xfffdf800) },
	{ cpu_to_le32(1), cpu_to_le32(0x100), cpu_to_le32(0xf57) },
	{ cpu_to_le32(1), cpu_to_le32(0x2000), cpu_to_le32(0x0) },
	{ cpu_to_le32(1), cpu_to_le32(0x4000), cpu_to_le32(0x0) },
	{ cpu_to_le32(1), cpu_to_le32(0x8000), cpu_to_le32(0x0) },
	{ cpu_to_le32(2), cpu_to_le32(0x100), cpu_to_le32(0xaaaaaabf) },
	{ cpu_to_le32(2), cpu_to_le32(0x200), cpu_to_le32(0xffffffff) },
	{ cpu_to_le32(2), cpu_to_le32(0x300), cpu_to_le32(0x555557ff) },
	{ cpu_to_le32(2), cpu_to_le32(0x400), cpu_to_le32(0xe0015555) },
	{ cpu_to_le32(2), cpu_to_le32(0x500), cpu_to_le32(0x1b5559f) },
	{ cpu_to_le32(2), cpu_to_le32(0xc00), cpu_to_le32(0x1) },
	{ cpu_to_le32(2), cpu_to_le32(0x4000), cpu_to_le32(0x7c2) },
	{ cpu_to_le32(2), cpu_to_le32(0x8000), cpu_to_le32(0x1f) },
	{ cpu_to_le32(54), cpu_to_le32(0x0), cpu_to_le32(0x1) },
	{ cpu_to_le32(54), cpu_to_le32(0x100), cpu_to_le32(0x5) },
};

/* ap-wake-sources as exported by firmware, including its fixed name fields. */
static const struct t6031_adt_wake_source j516c_wake[] = {
	{ cpu_to_le32(13), "AOP.GPIO.IRQ4" },
	{ cpu_to_le32(15), "AOP.GPIO.IRQ6" },
	{ cpu_to_le32(29), "AOP.OutboxNotEmpty" },
	{ cpu_to_le32(30), "AOP.CPUWakeupAP" },
	{ cpu_to_le32(43), "NUB.WakeupAP" },
	{ cpu_to_le32(46), "NUB.GPIO.IRQ2" },
	{ cpu_to_le32(52), "NUB.APWatchdog" },
	{ cpu_to_le32(53), "NUB.APWakeupTime" },
	{ cpu_to_le32(54), "NUB.SPMI0Sw0IRQ" },
	{ cpu_to_le32(55), "NUB.SPMI0Sw1IRQ" },
	{ cpu_to_le32(57), "NUB.SPMI0Sw3IRQ" },
	{ cpu_to_le32(108), "SMC.CPUWakeupAP" },
	{ cpu_to_le32(113), "SMC.OutboxNotEmpty" },
	{ cpu_to_le32(140), "ATC0.PMGRCIOWakeup" },
	{ cpu_to_le32(141), "ATC1.PMGRCIOWakeup" },
	{ cpu_to_le32(142), "ATC2.PMGRCIOWakeup" },
	{ cpu_to_le32(143), "ATC3.PMGRCIOWakeup" },
	{ cpu_to_le32(144), "ATC0.PMGRUSBWakeup" },
	{ cpu_to_le32(145), "ATC1.PMGRUSBWakeup" },
	{ cpu_to_le32(146), "ATC2.PMGRUSBWakeup" },
	{ cpu_to_le32(147), "ATC3.PMGRUSBWakeup" },
	{ cpu_to_le32(172), "MTP.DOCK.CHANNELS.AP0.IRQ" },
};

static void apple_sleep_test_t6031_banks(struct kunit *test)
{
	static const struct range expected[] = {
		{ 0x92800000, 0x929dffff }, { 0xa0280000, 0xa02e7fff },
		{ 0x92280000, 0x922d3fff }, { 0x208e80000, 0x208eaffff },
	};
	static const struct {
		u64 start;
		u64 size;
	} invalid[] = {
		{ 0x208e80001, 0x30000 }, { 0x208e80000, 0 }, { 0x208e80000, 7 },
		{ U64_MAX - 3, 8 }, { 0x929dfffc, 8 },
	};
	static const struct {
		u64 start;
		u64 size;
		u64 end;
	} valid_edges[] = {
		{ 0x927d0000, 0x30000, 0x927fffff },
		{ 0x929e0000, 0x30000, 0x92a0ffff },
		{ U64_MAX - 3, 4, U64_MAX },
	};
	struct range out[T6031_ADT_BANKS];
	__le64 (*reg)[2];
	unsigned int i;

	KUNIT_ASSERT_EQ(test, t6031_adt_banks(j516c_reg, sizeof(j516c_reg), out), 0);
	KUNIT_ASSERT_EQ(test, ARRAY_SIZE(out), ARRAY_SIZE(expected));
	KUNIT_EXPECT_MEMEQ(test, out, expected, sizeof(out));

	memset(out, 0xa5, sizeof(out));
	KUNIT_EXPECT_EQ(test, t6031_adt_banks(NULL, sizeof(j516c_reg), out), -EINVAL);
	KUNIT_EXPECT_EQ(test, t6031_adt_banks(j516c_reg, sizeof(j516c_reg), NULL), -EINVAL);
	KUNIT_EXPECT_EQ(test, t6031_adt_banks(j516c_reg, 0, out), -EINVAL);
	KUNIT_EXPECT_EQ(test, t6031_adt_banks(j516c_reg, sizeof(j516c_reg) - 1, out), -EINVAL);
	KUNIT_EXPECT_EQ(test, t6031_adt_banks(j516c_reg, 54 * sizeof(*j516c_reg), out), -ERANGE);
	KUNIT_EXPECT_NULL(test, memchr_inv(out, 0xa5, sizeof(out)));

	reg = kunit_kmalloc(test, sizeof(j516c_reg), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, reg);
	memcpy(reg, j516c_reg, sizeof(j516c_reg));
	for (i = 0; i < ARRAY_SIZE(invalid); i++) {
		reg[54][0] = cpu_to_le64(invalid[i].start);
		reg[54][1] = cpu_to_le64(invalid[i].size);
		KUNIT_EXPECT_EQ(test, t6031_adt_banks(reg, sizeof(j516c_reg), out), -EINVAL);
		KUNIT_EXPECT_NULL(test, memchr_inv(out, 0xa5, sizeof(out)));
	}
	for (i = 0; i < ARRAY_SIZE(valid_edges); i++) {
		reg[54][0] = cpu_to_le64(valid_edges[i].start);
		reg[54][1] = cpu_to_le64(valid_edges[i].size);
		KUNIT_ASSERT_EQ(test, t6031_adt_banks(reg, sizeof(j516c_reg), out), 0);
		KUNIT_EXPECT_EQ(test, out[3].start, valid_edges[i].start);
		KUNIT_EXPECT_EQ(test, out[3].end, valid_edges[i].end);
	}
}

static void apple_sleep_test_t6031_ps_inventory(struct kunit *test)
{
	static const u32 b123[] = { 122, 29, 112, 3 };
	static const u32 g93[] = { 122, 40, 112, 3 };
	struct range banks[T6031_ADT_BANKS];
	__le32 ps[ARRAY_SIZE(j516c_ps)][3];
	u32 counts[T6031_ADT_BANKS];

	KUNIT_ASSERT_EQ(test, t6031_adt_banks(j516c_reg, sizeof(j516c_reg), banks), 0);
	KUNIT_ASSERT_EQ(test, t6031_adt_ps_count(j516c_ps, sizeof(j516c_ps), banks, counts), 0);
	KUNIT_EXPECT_MEMEQ(test, counts, b123, sizeof(counts));
	/* On 23G93 bank 1 exported eleven additional MTP slots at +0x2000. */
	memcpy(ps, j516c_ps, sizeof(ps));
	ps[9][2] = cpu_to_le32(0x7ff);
	KUNIT_ASSERT_EQ(test, t6031_adt_ps_count(ps, sizeof(ps), banks, counts), 0);
	KUNIT_EXPECT_MEMEQ(test, counts, g93, sizeof(counts));
}

static void apple_sleep_test_t6031_ps_bounds(struct kunit *test)
{
	static const struct {
		u32 bank;
		u32 offset;
		u32 mask;
		int error;
	} cases[] = {
		{ 3, 0, 1, -ERANGE },
		{ 54, 2, 1, -EINVAL },
		{ 54, 2, 0, -EINVAL },
		{ 54, 0x30000, 1, -ERANGE },
		{ 54, 0x2ff08, BIT(31), -ERANGE },
		{ 54, U32_MAX - 3, BIT(31), -ERANGE },
		{ 54, 0, 1, -EEXIST },
		{ 0, 0x108, BIT(1), -EEXIST },
		{ 0, 0xf8, BIT(1), -EEXIST },
		{ 54, 0x100, BIT(1) | BIT(2), -EEXIST },
		{ 0, 0x5f8, BIT(0) | BIT(8), -EEXIST },
		{ 54, 0x200, 0x5, 0 },		/* Displaced by 256 bytes (32 words). */
		{ 0, 0x104, 1, 0 },		/* Distinct four-byte lattice. */
		{ 54, 0x2fffc, 1, 0 },		/* Ends at the bank boundary. */
		{ 54, 0x2ff04, BIT(31), 0 },	/* Bit 31 ends at the bank boundary. */
		{ 1, 0x68000, 0, 0 },		/* Aligned zero-mask past window. */
		{ 54, 0x30000, 0, 0 },		/* Aligned zero-mask at window end. */
	};
	static const u32 sentinel[] = { 11, 12, 13, 14 };
	__le32 ps[ARRAY_SIZE(j516c_ps) + 1][3];
	struct range banks[T6031_ADT_BANKS], bad_banks[T6031_ADT_BANKS];
	u32 counts[T6031_ADT_BANKS];
	__le32 *last = ps[ARRAY_SIZE(j516c_ps)];
	unsigned int i;

	KUNIT_ASSERT_EQ(test, t6031_adt_banks(j516c_reg, sizeof(j516c_reg), banks), 0);
	memcpy(ps, j516c_ps, sizeof(j516c_ps));
	memcpy(counts, sentinel, sizeof(counts));
	KUNIT_EXPECT_EQ(test, t6031_adt_ps_count(NULL, sizeof(j516c_ps), banks, counts), -EINVAL);
	KUNIT_EXPECT_EQ(test, t6031_adt_ps_count(ps, sizeof(j516c_ps), NULL, counts), -EINVAL);
	KUNIT_EXPECT_EQ(test, t6031_adt_ps_count(ps, sizeof(j516c_ps), banks, NULL), -EINVAL);
	KUNIT_EXPECT_EQ(test, t6031_adt_ps_count(ps, 0, banks, counts), -EINVAL);
	KUNIT_EXPECT_EQ(test, t6031_adt_ps_count(ps, sizeof(j516c_ps) - 1, banks, counts), -EINVAL);
	KUNIT_EXPECT_MEMEQ(test, counts, sentinel, sizeof(counts));

	/* A reversed range must be rejected before end - start subtraction. */
	memcpy(bad_banks, banks, sizeof(banks));
	bad_banks[3].start = banks[3].end;
	bad_banks[3].end = banks[3].start;
	KUNIT_EXPECT_EQ(test, t6031_adt_ps_count(j516c_ps, sizeof(j516c_ps), bad_banks, counts),
			-EINVAL);
	KUNIT_EXPECT_MEMEQ(test, counts, sentinel, sizeof(counts));

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		last[0] = cpu_to_le32(cases[i].bank);
		last[1] = cpu_to_le32(cases[i].offset);
		last[2] = cpu_to_le32(cases[i].mask);
		memcpy(counts, sentinel, sizeof(counts));
		KUNIT_EXPECT_EQ(test, t6031_adt_ps_count(ps, sizeof(ps), banks, counts),
				cases[i].error);
		if (cases[i].error)
			KUNIT_EXPECT_MEMEQ(test, counts, sentinel, sizeof(counts));
	}
}

/*
 * Cross-check the captured T6031 PMGR ADT against sleep_adt_ps_words() using
 * the four Linux PMGR provider apertures while the ADT keeps full bank windows.
 */
static void apple_sleep_test_t6031_adt_reader(struct kunit *test)
{
	static const __le64 ranges[] = {
		cpu_to_le64(0x0), cpu_to_le64(0x200000000), cpu_to_le64(0x400000000),
	};
	static const u32 fw272[T6031_ADT_BANKS] = { 122, 29, 112, 3 };
	struct resource res[T6031_ADT_BANKS] = {
		DEFINE_RES_MEM(0x292800000ULL, 0x4000),
		DEFINE_RES_MEM(0x2a0280000ULL, 0x4000),
		DEFINE_RES_MEM(0x292280000ULL, 0xc000),
		DEFINE_RES_MEM(0x408e80000ULL, 0x4000),
	};
	struct apple_sleep_test_adt *a = kunit_kzalloc(test, sizeof(*a), GFP_KERNEL);
	struct range banks[T6031_ADT_BANKS];
	u32 offline[T6031_ADT_BANKS];
	u32 *words[T6031_ADT_BANKS] = {};
	u32 *none[T6031_ADT_BANKS] = {};
	unsigned int count[T6031_ADT_BANKS];
	unsigned int b, i;

	KUNIT_ASSERT_NOT_NULL(test, a);
	a->test = test;
	KUNIT_ASSERT_EQ(test, t6031_adt_banks(j516c_reg, sizeof(j516c_reg), banks), 0);
	KUNIT_ASSERT_EQ(test, t6031_adt_ps_count(j516c_ps, sizeof(j516c_ps), banks, offline), 0);

	apple_sleep_test_adt_node(a, 3, 1);
	apple_sleep_test_adt_name(a, "device-tree");
	apple_sleep_test_adt_u32(a, "#address-cells", 2);
	apple_sleep_test_adt_u32(a, "#size-cells", 2);
	apple_sleep_test_adt_node(a, 4, 1);
	apple_sleep_test_adt_name(a, "arm-io");
	apple_sleep_test_adt_u32(a, "#address-cells", 2);
	apple_sleep_test_adt_u32(a, "#size-cells", 2);
	apple_sleep_test_adt_prop(a, "ranges", ranges, sizeof(ranges));
	apple_sleep_test_adt_node(a, 4, 0);
	apple_sleep_test_adt_prop(a, "compatible", "pmgr1,t6031", sizeof("pmgr1,t6031"));
	apple_sleep_test_adt_name(a, "pmgr");
	apple_sleep_test_adt_prop(a, "reg", j516c_reg, sizeof(j516c_reg));
	apple_sleep_test_adt_prop(a, "ps-regs", j516c_ps, sizeof(j516c_ps));

	/* Two resources cannot cover banks 2 and 54. */
	KUNIT_EXPECT_EQ(test, sleep_adt_ps_words(a->buf, a->len, res, 2, none, count), -ERANGE);

	KUNIT_ASSERT_EQ(test, sleep_adt_ps_words(a->buf, a->len, res, T6031_ADT_BANKS, none,
						 count), 0);
	for (b = 0; b < T6031_ADT_BANKS; b++) {
		KUNIT_ASSERT_EQ(test, count[b], fw272[b]);
		KUNIT_EXPECT_EQ(test, count[b], offline[b]);
		words[b] = kunit_kcalloc(test, count[b], sizeof(u32), GFP_KERNEL);
		KUNIT_ASSERT_NOT_NULL(test, words[b]);
	}
	KUNIT_ASSERT_EQ(test, sleep_adt_ps_words(a->buf, a->len, res, T6031_ADT_BANKS, words,
						 count), 0);
	for (b = 0; b < T6031_ADT_BANKS; b++) {
		KUNIT_ASSERT_EQ(test, count[b], fw272[b]);
		for (i = 0; i < count[b]; i++)
			KUNIT_EXPECT_EQ(test, words[b][i] % SLEEP_ADT_PS_STRIDE, 0U);
	}
	KUNIT_EXPECT_EQ(test, words[0][0], 0x0U);
	KUNIT_EXPECT_EQ(test, words[1][count[1] - 1], 0x158U);
	KUNIT_EXPECT_EQ(test, words[3][0], 0x0U);
	KUNIT_EXPECT_EQ(test, words[3][1], 0x100U);
	KUNIT_EXPECT_EQ(test, words[3][2], 0x110U);
}

static void apple_sleep_test_t6031_wake_sources(struct kunit *test)
{
	static const u32 expected[T6031_WAKE_WORDS] = {
		0x6000a000, 0x02f04800, 0, 0x00021000, 0x000ff000, 0x1000,
	};
	struct apple_sleep_wake_name names[ARRAY_SIZE(j516c_wake)];
	const struct apple_sleep_soc *soc = &t6031_sleep_soc;
	u32 mask[T6031_WAKE_WORDS];
	unsigned int i;

	KUNIT_ASSERT_EQ(test, t6031_adt_wake_sources(j516c_wake, sizeof(j516c_wake), names,
						     ARRAY_SIZE(names), mask), 22);
	KUNIT_ASSERT_EQ(test, ARRAY_SIZE(names), soc->nwake_names);
	KUNIT_EXPECT_MEMEQ(test, mask, expected, sizeof(mask));
	KUNIT_EXPECT_EQ(test, soc->wake_last_word, GENMASK(13, 0));
	for (i = 0; i < soc->nwake_names; i++) {
		KUNIT_EXPECT_EQ(test, names[i].id, soc->wake_names[i].id);
		KUNIT_EXPECT_STREQ(test, names[i].name, soc->wake_names[i].name);
	}
}

static void apple_sleep_test_t6031_wake_rejects(struct kunit *test)
{
	static const struct {
		size_t len;
		size_t capacity;
		u32 last_id;
		const char *last_name;
		int error;
	} cases[] = {
		{ 0, 22, 172, "last", -EINVAL },
		{ sizeof(j516c_wake) - 1, 22, 172, "last", -EINVAL },
		{ sizeof(j516c_wake), 21, 172, "last", -E2BIG },
		{ sizeof(j516c_wake), 22, 53, "last", -EEXIST },
		{ sizeof(j516c_wake), 22, 270, "last", -ERANGE },
		{ sizeof(j516c_wake), 22, 288, "last", -ERANGE },
		{ sizeof(j516c_wake), 22, U32_MAX, "last", -ERANGE },
		{ sizeof(j516c_wake), 22, 172, "", -EINVAL },
		{ sizeof(j516c_wake), 22, 172, NULL, -EINVAL },
	};
	struct apple_sleep_wake_name names[ARRAY_SIZE(j516c_wake)];
	struct t6031_adt_wake_source *src, *last;
	u32 mask[T6031_WAKE_WORDS];
	unsigned int i;

	src = kunit_kmalloc(test, sizeof(j516c_wake), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, src);
	memcpy(src, j516c_wake, sizeof(j516c_wake));
	memset(names, 0x5a, sizeof(names));
	memset(mask, 0xa5, sizeof(mask));
	KUNIT_EXPECT_EQ(test, t6031_adt_wake_sources(NULL, sizeof(j516c_wake), names,
						     ARRAY_SIZE(names), mask), -EINVAL);
	KUNIT_EXPECT_EQ(test, t6031_adt_wake_sources(src, sizeof(j516c_wake), NULL,
						     ARRAY_SIZE(names), mask), -EINVAL);
	KUNIT_EXPECT_EQ(test, t6031_adt_wake_sources(src, sizeof(j516c_wake), names,
						     ARRAY_SIZE(names), NULL), -EINVAL);
	KUNIT_EXPECT_NULL(test, memchr_inv(names, 0x5a, sizeof(names)));
	KUNIT_EXPECT_NULL(test, memchr_inv(mask, 0xa5, sizeof(mask)));

	last = &src[ARRAY_SIZE(j516c_wake) - 1];
	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		last->id = cpu_to_le32(cases[i].last_id);
		if (cases[i].last_name)
			strscpy(last->name, cases[i].last_name);
		else
			memset(last->name, 'X', sizeof(last->name));
		KUNIT_EXPECT_EQ(test, t6031_adt_wake_sources(src, cases[i].len, names,
							     cases[i].capacity, mask),
				cases[i].error);
		KUNIT_EXPECT_NULL(test, memchr_inv(names, 0x5a, sizeof(names)));
		KUNIT_EXPECT_NULL(test, memchr_inv(mask, 0xa5, sizeof(mask)));
	}
}

static void apple_sleep_test_t6031_wake_masks(struct kunit *test)
{
	static const u32 sentinel = 0xa5a55a5aU;
	const struct apple_sleep_soc *soc = &t6031_sleep_soc;
	struct apple_sleep *s = kunit_kzalloc(test, sizeof(*s), GFP_KERNEL);
	u32 bytes = soc->wake_words * sizeof(u32);
	u32 enabled[9] = {}, mask[WAKE_WORDS + 1];
	unsigned int i, w;

	KUNIT_ASSERT_NOT_NULL(test, s);
	s->soc = soc;
	KUNIT_EXPECT_EQ(test, soc->wake_words, 9U);
	KUNIT_EXPECT_EQ(test, soc->wake_mask, 0x0cU);
	KUNIT_EXPECT_EQ(test, soc->wake_status, 0x30U);
	KUNIT_EXPECT_EQ(test, soc->wake_mask + bytes, soc->wake_status);
	KUNIT_EXPECT_EQ(test, soc->wake_status + bytes, le64_to_cpu(j516c_reg[5][1]));
	KUNIT_EXPECT_EQ(test, soc->wake_last_word, 0x3fffU);
	KUNIT_EXPECT_EQ(test, T6031_WAKE_LAST_ID, 269);
	KUNIT_EXPECT_EQ(test, 32 * (soc->wake_words - 1) + hweight32(soc->wake_last_word), 270U);
	KUNIT_ASSERT_EQ(test, soc->wake_words, ARRAY_SIZE(enabled));
	KUNIT_ASSERT_LE(test, soc->wake_words, WAKE_WORDS);
	KUNIT_ASSERT_EQ(test, ARRAY_SIZE(j516c_wake), 22U);
	KUNIT_ASSERT_LT(test, ARRAY_SIZE(j516c_wake), ARRAY_SIZE(s->wake_enable));

	/* Empty wake list masks all 270 valid sources without touching the sentinel. */
	mask[soc->wake_words] = sentinel;
	sleep_wake_masks(s, mask);
	for (w = 0; w < ARRAY_SIZE(enabled); w++)
		KUNIT_EXPECT_EQ_MSG(test, mask[w], w == 8 ? 0x3fffU : U32_MAX,
				    "empty word %u", w);
	KUNIT_EXPECT_EQ(test, mask[soc->wake_words], sentinel);

	/* Exercise each ADT source as it is enabled and check every untouched bit. */
	for (i = 0; i < ARRAY_SIZE(j516c_wake); i++) {
		u32 id = le32_to_cpu(j516c_wake[i].id);

		KUNIT_ASSERT_LT(test, id, 270U);
		s->wake_enable[s->wake_enable_count++] = id;
		enabled[id / 32] |= BIT(id % 32);
		sleep_wake_masks(s, mask);
		for (w = 0; w < ARRAY_SIZE(enabled); w++) {
			u32 valid = w == 8 ? 0x3fff : U32_MAX;

			KUNIT_EXPECT_EQ_MSG(test, mask[w], valid & ~enabled[w],
					    "source %u word %u", id, w);
		}
	}

	/* The highest implemented source has no board name. */
	s->wake_enable[s->wake_enable_count++] = 269;
	sleep_wake_masks(s, mask);
	KUNIT_EXPECT_EQ(test, mask[8], 0x1fffU);

	/* Out-of-domain IDs 270 and 288 leave all nine words and the sentinel intact. */
	mask[soc->wake_words] = sentinel;
	s->wake_enable[0] = 270;
	s->wake_enable[1] = 288;
	s->wake_enable_count = 2;
	sleep_wake_masks(s, mask);
	for (w = 0; w < ARRAY_SIZE(enabled); w++)
		KUNIT_EXPECT_EQ_MSG(test, mask[w], w == 8 ? 0x3fffU : U32_MAX,
				    "invalid ids word %u", w);
	KUNIT_EXPECT_EQ(test, mask[soc->wake_words], sentinel);
}

static void apple_sleep_test_t6031_apertures(struct kunit *test)
{
	static const u32 pages[] = { SZ_4K, SZ_16K, SZ_64K };
	static const struct range owner[] = {
		{ 0x2a02d4000ULL, 0x2a02d7fffULL },	/* wdt */
		{ 0x2a1014000ULL, 0x2a10140ffULL },	/* nub_spmi */
		{ 0x292280000ULL, 0x29228bfffULL },	/* pmgr */
		{ 0x292800000ULL, 0x292803fffULL },	/* pmgr1 */
		{ 0x292818000ULL, 0x29281bfffULL },	/* pmgr_cio, mcc */
		{ 0x2a0280000ULL, 0x2a0283fffULL },	/* pmgr_mini */
		{ 0x408e80000ULL, 0x408e83fffULL },	/* pmgr_gfx */
		{ 0x2903d0000ULL, 0x2903d3fffULL },	/* pmgr_dcp */
		{ 0x29003c000ULL, 0x29004ffffULL },	/* nco */
		{ 0x2903c0000ULL, 0x2903dffffULL },	/* mcc */
		{ 0x2904d0000ULL, 0x2904d149bULL },	/* mcc */
		{ 0x220000000ULL, 0x22fffffffULL },	/* mcc: amcc0-7 */
		{ 0x290000000ULL, 0x29007ffffULL },	/* error-handler[1], event-log[15] */
		{ 0x292800000ULL, 0x2929dffffULL },	/* error-handler[2] */
		{ 0x2928e0000ULL, 0x2928e3fffULL },	/* event-log[3] */
		{ 0x292880000ULL, 0x29289bfffULL },	/* event-log[5] */
		{ 0x29020c000ULL, 0x29020ffffULL },	/* event-log[24] */
		{ 0x2a0000000ULL, 0x2a001ffffULL },	/* error-handler[20] */
	};
	const struct range window[] = {
		{ T6031_COMMIT_PA, T6031_COMMIT_PA + sizeof(u32) - 1 },
		{ T6031_DPE_PA, T6031_DPE_PA + T6031_DPE_SIZE - 1 },
	};
	const struct range legacy_wake = {
		j516c_pmgr_pa(5), j516c_pmgr_pa(5) + le64_to_cpu(j516c_reg[5][1]) - 1,
	};
	const struct resource commit_res = DEFINE_RES_MEM(T6031_COMMIT_PA, sizeof(u32));
	const struct resource wdt_res = DEFINE_RES_MEM(0x2a02d4000ULL, 0x4000);
	u64 wdt_end = wdt_res.end;
	unsigned int i, j;

	KUNIT_EXPECT_EQ(test, T6031_COMMIT_PA, j516c_pmgr_pa(55) + 0x4000);
	KUNIT_EXPECT_EQ(test, T6031_COMMIT_VALUE, 1U);
	KUNIT_EXPECT_LE(test, T6031_COMMIT_PA + sizeof(u32),
			j516c_pmgr_pa(55) + le64_to_cpu(j516c_reg[55][1]));
	KUNIT_EXPECT_EQ(test, T6031_DPE_PA, j516c_pmgr_pa(48));
	KUNIT_EXPECT_EQ(test, T6031_DPE_SIZE, le64_to_cpu(j516c_reg[48][1]));
	KUNIT_EXPECT_FALSE(test, apple_sleep_wdt_same_block(&commit_res, &wdt_res));
	for (i = 0; i < ARRAY_SIZE(pages); i++) {
		KUNIT_EXPECT_LT(test, wdt_end / pages[i], T6031_COMMIT_PA / pages[i]);
		KUNIT_EXPECT_EQ(test, T6031_COMMIT_PA / pages[i],
				(T6031_COMMIT_PA + sizeof(u32) - 1) / pages[i]);
	}

	/* Both named binding windows stay pairwise disjoint and clear of board owners. */
	for (i = 0; i < ARRAY_SIZE(window); i++) {
		KUNIT_EXPECT_LE(test, window[i].start, window[i].end);
		for (j = 0; j < ARRAY_SIZE(owner); j++)
			KUNIT_EXPECT_FALSE_MSG(test, range_overlaps(&window[i], &owner[j]),
					       "window %u owner %u", i, j);
		for (j = i + 1; j < ARRAY_SIZE(window); j++)
			KUNIT_EXPECT_FALSE_MSG(test, range_overlaps(&window[i], &window[j]),
					       "windows %u and %u", i, j);
	}

	/* Positive control: the legacy unnamed wake window intersects error-handler[20]. */
	KUNIT_EXPECT_TRUE(test, range_overlaps(&legacy_wake, &owner[ARRAY_SIZE(owner) - 1]));
}

static void apple_sleep_test_t6031_cluster_gates(struct kunit *test)
{
	/* Six 28-byte ADT cluster row headers: byte 3 is logical 1..6, byte 0 physical 0..5. */
	static const u32 cluster_rows[] = {
		0x01000000, 0x02000001, 0x03010402,
		0x04050203, 0x05000004, 0x06050305,
	};
	static const u32 cpm[] = { 0x100, 0x108, 0x110 };
	static const u64 cpm_pa[] = { T6031_CPM_E_PA, T6031_CPM_P0_PA, T6031_CPM_P1_PA };
	u32 visited = 0;
	unsigned int i;

	KUNIT_EXPECT_EQ(test, T6031_CLUSTER_CTL_PA, j516c_pmgr_pa(44));
	KUNIT_EXPECT_EQ(test, T6031_CLUSTER_FIRST_ID, 1U);
	KUNIT_EXPECT_EQ(test, T6031_CLUSTER_LAST_ID, 6U);
	for (i = 0; i < ARRAY_SIZE(cluster_rows); i++) {
		u32 logical = cluster_rows[i] >> 24;
		u32 phys = cluster_rows[i] & 0xffU;

		KUNIT_EXPECT_GE(test, logical, T6031_CLUSTER_FIRST_ID);
		KUNIT_EXPECT_LE(test, logical, T6031_CLUSTER_LAST_ID);
		KUNIT_EXPECT_EQ(test, T6031_CLUSTER_WORD(logical), phys * sizeof(u32));
		visited |= BIT(phys);
	}
	KUNIT_EXPECT_EQ(test, visited, 0x3fU);
	KUNIT_EXPECT_EQ(test, t6031_sleep_soc.ncluster_cpu, 3U);
	KUNIT_EXPECT_EQ(test, t6031_sleep_soc.cluster_cpu[0], 0U);
	KUNIT_EXPECT_EQ(test, t6031_sleep_soc.cluster_cpu[1], 4U);
	KUNIT_EXPECT_EQ(test, t6031_sleep_soc.cluster_cpu[2], 8U);
	KUNIT_EXPECT_EQ(test, T6031_CLUSTER_REQUEST, 0xfU);
	KUNIT_EXPECT_EQ(test, T6031_CLUSTER_BUSY, 0x10U);
	KUNIT_EXPECT_EQ(test, T6031_PWRGATE_PA, j516c_pmgr_pa(38));
	KUNIT_EXPECT_EQ(test, t6031_sleep_soc.pwrgate_wake[0], 0U);
	KUNIT_EXPECT_EQ(test, t6031_sleep_soc.pwrgate_wake[1], 0x40U);
	for (i = 0; i < ARRAY_SIZE(cpm); i++)
		KUNIT_EXPECT_EQ(test, T6031_PWRGATE_CPM(i), cpm[i]);
	KUNIT_EXPECT_EQ(test, T6031_PWRGATE_ENABLE, 0x80000000U);
	KUNIT_EXPECT_EQ(test, T6031_PS_SLEEP_DEPTH, 0x30000000U);
	KUNIT_EXPECT_EQ(test, T6031_CLLT_PA, j516c_pmgr_pa(43));
	KUNIT_EXPECT_EQ(test, T6031_CLLT_AGENT0, 0x40U);
	KUNIT_EXPECT_EQ(test, T6031_CLLT_AGENT2, 0x50U);
	KUNIT_EXPECT_EQ(test, T6031_CPM_SIZE, 0xb028U);
	KUNIT_EXPECT_EQ(test, T6031_CPM_RESTORE_OFF, 0x40f8U);
	for (i = 0; i < ARRAY_SIZE(cpm_pa); i++) {
		KUNIT_EXPECT_EQ(test, cpm_pa[i], 0x210e40000ULL + (u64)i * 0x1000000ULL);
		KUNIT_EXPECT_LE(test, T6031_CPM_RESTORE_OFF + sizeof(u64), T6031_CPM_SIZE);
	}
}

static void apple_sleep_test_t6031_dpe(struct kunit *test)
{
	static const u16 dpe_words[] = T6031_DPE_WORDS;
	static const u16 words[] = { 0x300, 0, 0x200 };
	unsigned int i, w;

	KUNIT_EXPECT_EQ(test, T6031_DPE_PA, j516c_pmgr_pa(48));
	KUNIT_EXPECT_EQ(test, T6031_DPE_SIZE, le64_to_cpu(j516c_reg[48][1]));
	KUNIT_ASSERT_EQ(test, ARRAY_SIZE(dpe_words), ARRAY_SIZE(words));
	KUNIT_EXPECT_MEMEQ(test, dpe_words, words, sizeof(words));
	KUNIT_EXPECT_EQ(test, T6031_DPE_ENABLE, 1U);
	KUNIT_ASSERT_EQ(test, T6031_DPE_BLOCKS, 14U);
	for (i = 0; i < T6031_DPE_BLOCKS; i++) {
		u32 offset = T6031_DPE_BLOCK(i);

		KUNIT_EXPECT_EQ(test, offset, 0x2400U + 0x400 * i);
		for (w = 0; w < ARRAY_SIZE(words); w++)
			KUNIT_EXPECT_LE(test, offset + dpe_words[w] + sizeof(u32),
					le64_to_cpu(j516c_reg[48][1]));
	}
	KUNIT_EXPECT_EQ(test, T6031_DPE_BLOCK(T6031_DPE_BLOCKS - 1), 0x5800U);
}

static void apple_sleep_test_t6031_clocks(struct kunit *test)
{
	static const u32 clk_mux[] = T6031_CLK_MUX_ORDER;
	static const u64 mux[] = {
		0x290038070, 0x290038078, 0x290038074, 0x290038068, 0x290038064,
	};
	unsigned int i;

	KUNIT_EXPECT_EQ(test, T6031_CLKGEN_PA, j516c_pmgr_pa(3));
	KUNIT_ASSERT_EQ(test, ARRAY_SIZE(clk_mux), ARRAY_SIZE(mux));
	for (i = 0; i < ARRAY_SIZE(mux); i++)
		KUNIT_EXPECT_EQ(test, T6031_CLKGEN_PA + clk_mux[i], mux[i]);
	KUNIT_EXPECT_EQ(test, T6031_CLK_MUX_KEEP, 0x70ffffffU);
	KUNIT_EXPECT_EQ(test, T6031_CLK_MUX_PARK, 0x80000000U);
	KUNIT_EXPECT_EQ(test, T6031_CLK_MUX_BUSY, 0x40000000U);
	KUNIT_EXPECT_EQ(test, (0x5f123456U & T6031_CLK_MUX_KEEP) | T6031_CLK_MUX_PARK,
			0xd0123456U);
	KUNIT_EXPECT_EQ(test, T6031_CLK_PERF_PA, j516c_pmgr_pa(57));
	KUNIT_EXPECT_EQ(test, T6031_CLK_PERF_FAB, 0U);
	KUNIT_EXPECT_EQ(test, T6031_CLK_PERF_DCS, 0x400U);
	KUNIT_EXPECT_EQ(test, T6031_CLK_PERF_STATE_MASK, 0xfU);
	KUNIT_EXPECT_EQ(test, T6031_CLK_PERF_BUSY, 0x80000000U);
	KUNIT_EXPECT_EQ(test, T6031_CLK_PERF_FAB_STEP, 4U);
	KUNIT_EXPECT_EQ(test, T6031_CLK_PERF_FAB_SLEEP, 3U);
	KUNIT_EXPECT_EQ(test, T6031_CLK_PERF_DCS_STEP, 8U);
	KUNIT_EXPECT_EQ(test, T6031_CLK_PERF_DCS_SLEEP, 6U);
	KUNIT_EXPECT_EQ(test, T6031_CLK_PERF_DCS_WAKE, 10U);
}

static void apple_sleep_test_t6031_keep_alive(struct kunit *test)
{
	u32 last = (T6031_KEEP_ALIVE_COUNT - 1) * T6031_KEEP_ALIVE_STRIDE;
	u32 span = T6031_KEEP_ALIVE_COUNT * T6031_KEEP_ALIVE_STRIDE;

	KUNIT_EXPECT_EQ(test, T6031_KEEP_ALIVE_COUNT, 35U);
	KUNIT_EXPECT_EQ(test, T6031_KEEP_ALIVE_STRIDE, 0x44U);
	KUNIT_EXPECT_EQ(test, last, 0x908U);
	KUNIT_EXPECT_EQ(test, last + sizeof(u32), 0x90cU);
	KUNIT_EXPECT_EQ(test, span, 0x94cU);
	KUNIT_EXPECT_EQ(test, T6031_KEEP_ALIVE_BANK0_PA, j516c_pmgr_pa(0) + 0x1dc000);
	KUNIT_EXPECT_EQ(test, T6031_KEEP_ALIVE_BANK2_PA, j516c_pmgr_pa(2) + 0x50000);
	KUNIT_EXPECT_LE(test, T6031_KEEP_ALIVE_BANK0_PA + span,
			j516c_pmgr_pa(0) + le64_to_cpu(j516c_reg[0][1]));
	KUNIT_EXPECT_LE(test, T6031_KEEP_ALIVE_BANK2_PA + span,
			j516c_pmgr_pa(2) + le64_to_cpu(j516c_reg[2][1]));
}

static void apple_sleep_test_t6031_dcs_pg(struct kunit *test)
{
	static const u32 old[] = { 0, U32_MAX, 0xaaaaaaaa, 0x55555555 };
	u64 prev = 0;
	unsigned int k, ch, i, count = 0;

	KUNIT_ASSERT_EQ(test, t6031_sleep_soc.namcc, 8U);
	KUNIT_ASSERT_EQ(test, T6031_DCS_PER_AMCC, 4U);
	KUNIT_EXPECT_EQ(test, T6031_AMCC(0) + T6031_DCS_PG(0), 0x220200020ULL);
	/* mcc reg[3..10] describes eight successive 32 MiB windows. */
	for (k = 0; k < t6031_sleep_soc.namcc; k++) {
		u64 base = 0x220000000ULL + k * SZ_32M;

		for (ch = 0; ch < T6031_DCS_PER_AMCC; ch++) {
			u64 addr = T6031_AMCC(k) + T6031_DCS_PG(ch);

			KUNIT_EXPECT_EQ(test, addr, base + 0x200020 + 0x200000 * ch);
			KUNIT_EXPECT_GT(test, addr, prev);
			KUNIT_EXPECT_LE(test, addr + sizeof(u32), base + SZ_32M);
			prev = addr;
			count++;
		}
	}
	KUNIT_EXPECT_EQ(test, count, 32U);
	KUNIT_EXPECT_EQ(test, prev, 0x22e800020ULL);
	for (i = 0; i < ARRAY_SIZE(old); i++) {
		u32 preserved = old[i] & ~0x1100U;

		KUNIT_EXPECT_EQ(test, T6031_DCS_PG_VALUE(old[i], 0), preserved | 0x100U);
		KUNIT_EXPECT_EQ(test, T6031_DCS_PG_VALUE(old[i], 1), preserved | 0x1100U);
	}
	KUNIT_EXPECT_EQ(test, T6031_CLUSTER_CTL_PA + T6031_DRAM_ACCESS_DIS_OFF, 0x29281a030ULL);
	KUNIT_EXPECT_LE(test, T6031_DRAM_ACCESS_DIS_OFF + sizeof(u32),
			le64_to_cpu(j516c_reg[44][1]));
}

static void apple_sleep_test_t6031_pmu_smc(struct kunit *test)
{
	KUNIT_EXPECT_EQ(test, t6031_sleep_soc.pmu_usid, 0xb);
	KUNIT_EXPECT_EQ(test, t6031_sleep_soc.pmu_sleep_reg, 0xf801);
	KUNIT_EXPECT_EQ(test, t6031_sleep_soc.pmu_sleep_val, 0x50);
	KUNIT_EXPECT_EQ(test, T6031_VDD_CIO_KEY, 0x706d5643U);
	KUNIT_EXPECT_EQ(test, T6031_VDD_CIO_OFF, 0x100U);
	KUNIT_EXPECT_EQ(test, T6031_VDD_CIO_ON, 0x101U);
	KUNIT_EXPECT_EQ(test, T6031_SLEEP_EVENT_KEY, 0x4d425345U);
	KUNIT_EXPECT_EQ(test, T6031_WILL_SLEEP, 0x736c7077U);
	KUNIT_EXPECT_EQ(test, T6031_QUIESCE, 0x736c7061U);
	KUNIT_EXPECT_NE(test, T6031_QUIESCE, 0x534c5041U);
}

static struct kunit_case apple_sleep_test_cases[] = {
	KUNIT_CASE(apple_sleep_test_t6031_wake_masks),
	KUNIT_CASE(apple_sleep_test_t6031_apertures),
	KUNIT_CASE(apple_sleep_test_t6031_cluster_gates),
	KUNIT_CASE(apple_sleep_test_t6031_dpe),
	KUNIT_CASE(apple_sleep_test_t6031_clocks),
	KUNIT_CASE(apple_sleep_test_t6031_keep_alive),
	KUNIT_CASE(apple_sleep_test_t6031_dcs_pg),
	KUNIT_CASE(apple_sleep_test_t6031_pmu_smc),
	KUNIT_CASE(apple_sleep_test_t6031_profile),
	KUNIT_CASE(apple_sleep_test_t6031_cpu_bits),
	KUNIT_CASE(apple_sleep_test_cpu_start_snapshot),
	KUNIT_CASE(apple_sleep_test_t6030_inventory),
	KUNIT_CASE(apple_sleep_test_t6031_wdt_isolation),
	KUNIT_CASE(apple_sleep_test_t6031_banks),
	KUNIT_CASE(apple_sleep_test_t6031_ps_inventory),
	KUNIT_CASE(apple_sleep_test_t6031_ps_bounds),
	KUNIT_CASE(apple_sleep_test_t6031_adt_reader),
	KUNIT_CASE(apple_sleep_test_t6031_wake_sources),
	KUNIT_CASE(apple_sleep_test_t6031_wake_rejects),
	KUNIT_CASE(apple_sleep_test_adt_ps),
	KUNIT_CASE(apple_sleep_test_adt_profiles),
	KUNIT_CASE(apple_sleep_test_layout),
	KUNIT_CASE(apple_sleep_test_t6050),
	KUNIT_CASE(apple_sleep_test_j716c_inventory),
	KUNIT_CASE(apple_sleep_test_unavailable),
	KUNIT_CASE(apple_sleep_test_j716c_full),
	KUNIT_CASE(apple_sleep_test_j714s_unchanged),
	KUNIT_CASE(apple_sleep_test_region_rejects_bad_inventory),
	KUNIT_CASE(apple_sleep_test_known_profiles),
	KUNIT_CASE(apple_sleep_test_ops),
	KUNIT_CASE(apple_sleep_test_words),
	KUNIT_CASE(apple_sleep_test_books),
	KUNIT_CASE(apple_sleep_test_wake_names),
	KUNIT_CASE(apple_sleep_test_wdt_handoff),
	KUNIT_CASE(apple_sleep_test_t6050_spmi_ack),
	KUNIT_CASE(apple_sleep_test_apcie_slots),
	KUNIT_CASE(apple_sleep_test_t6040_wdt_span),
	KUNIT_CASE(apple_sleep_test_slp_ddr_voters),
	KUNIT_CASE(apple_sleep_test_t8103_gates),
	KUNIT_CASE(apple_sleep_test_coproc_lowers),
	KUNIT_CASE(apple_sleep_test_coproc_quiesced),
	KUNIT_CASE(apple_sleep_test_s2idle_safety),
	KUNIT_CASE(apple_sleep_test_t8132_amcc1_stop),
	KUNIT_CASE(apple_sleep_test_external_dark_wake),
	KUNIT_CASE(apple_sleep_test_disabled_gate),
	KUNIT_CASE(apple_sleep_test_t8152_topology),
	{}
};

static struct kunit_suite apple_sleep_test_suite = {
	.name = "apple-sleep-soc-data",
	.test_cases = apple_sleep_test_cases,
};
kunit_test_suite(apple_sleep_test_suite);
