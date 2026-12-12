/* SPDX-License-Identifier: GPL-2.0-only */
/* Exercise the admission predicate used for Speaker/Speakers DT links. */
#include <kunit/device.h>
#include <kunit/test.h>

static int macaudio_test_idle_failure(struct snd_soc_dai *dai, unsigned int tx_mask,
				      unsigned int rx_mask, int tx_mode, int rx_mode)
{
	return -EIO;
}

static void macaudio_admission_idle_failure(struct kunit *test)
{
	static const struct snd_soc_dai_ops ops = {
		.set_tdm_idle = macaudio_test_idle_failure,
	};
	struct snd_soc_dai_driver driver = { .ops = &ops };
	struct ma_codec_idle idle[3] = {
		{ .idle_mode = SND_SOC_DAI_TDM_IDLE_ZERO, .idle_mask = BIT(1) },
	};
	struct macaudio_link_props props = {
		.is_speakers = true,
		.tdm_mask = BIT(0) | BIT(2) | BIT(4),
		.codecs = idle,
	};
	struct snd_soc_dai *amps[ARRAY_SIZE(idle)];
	struct snd_soc_pcm_runtime *rtd;
	struct macaudio_snd_data *ma;
	struct device *dev;
	unsigned int i;

	dev = kunit_device_register(test, "macaudio-tdm");
	KUNIT_ASSERT_NOT_ERR_OR_NULL(test, dev);
	ma = kunit_kzalloc(test, sizeof(*ma), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, ma);
	ma->link_props = &props;
	snd_soc_card_set_drvdata(&ma->card, ma);
	rtd = kunit_kzalloc(test, sizeof(*rtd), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, rtd);
	rtd->card = &ma->card;
	rtd->dai_link = kunit_kzalloc(test, sizeof(*rtd->dai_link), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, rtd->dai_link);
	rtd->dai_link->num_codecs = ARRAY_SIZE(amps);
	rtd->dais = amps;
	for (i = 0; i < ARRAY_SIZE(amps); i++) {
		amps[i] = kunit_kzalloc(test, sizeof(*amps[i]), GFP_KERNEL);
		KUNIT_ASSERT_NOT_NULL(test, amps[i]);
		amps[i]->driver = &driver;
		amps[i]->dev = dev;
		amps[i]->name = "amp";
	}

	/* An idle failure on the first amp must stop the whole backend. */
	KUNIT_EXPECT_EQ(test, macaudio_be_init(rtd), -EIO);
	KUNIT_EXPECT_EQ(test, snd_soc_dai_tdm_mask_get(amps[1], SNDRV_PCM_STREAM_PLAYBACK), 0U);

	idle[0].idle_mode = SND_SOC_DAI_TDM_IDLE_NONE;
	KUNIT_EXPECT_EQ(test, macaudio_be_init(rtd), 0);
	KUNIT_EXPECT_EQ(test, snd_soc_dai_tdm_mask_get(amps[2], SNDRV_PCM_STREAM_PLAYBACK), BIT(4));
}

static void macaudio_admission_needs_a_safe_level(struct kunit *test)
{
	struct macaudio_platform_cfg cfg;

	/* Generic apple,macaudio plus a DT Speaker backend. */
	KUNIT_EXPECT_FALSE(test, macaudio_speakers_allowed(&macaudio_fallback_cfg));
	KUNIT_EXPECT_FALSE(test, macaudio_speakers_allowed(&macaudio_j45x_cfg));
	KUNIT_EXPECT_TRUE(test, macaudio_speakers_allowed(&macaudio_j413_cfg));
	KUNIT_EXPECT_TRUE(test, macaudio_speakers_allowed(&macaudio_j700_cfg));
	/*
	 * The AOP-fed machines: J714 (also K114 and K116), J716 (v2-only),
	 * J813, J704 and J873 admitted
	 */
	KUNIT_EXPECT_TRUE(test, macaudio_speakers_allowed(&macaudio_j714_cfg));
	KUNIT_EXPECT_TRUE(test, macaudio_speakers_allowed(&macaudio_j716_cfg));
	KUNIT_EXPECT_EQ(test, macaudio_j716_cfg.safe_vol, 0);
	KUNIT_EXPECT_TRUE(test, macaudio_speakers_allowed(&macaudio_j773g_cfg));
	KUNIT_EXPECT_EQ(test, macaudio_j773g_cfg.safe_vol, 0);
	KUNIT_EXPECT_TRUE(test, macaudio_speakers_allowed(&macaudio_j813_cfg));
	KUNIT_EXPECT_TRUE(test, macaudio_speakers_allowed(&macaudio_j873_cfg));
	/* The Mac Studio M5: no sense and no protection owner yet, speaker off */
	KUNIT_EXPECT_FALSE(test, macaudio_speakers_allowed(&macaudio_j775_cfg));
	/* J704: the J714s speaker system on J813's fabric, J815's safe level */
	KUNIT_EXPECT_TRUE(test, macaudio_speakers_allowed(&macaudio_j704_cfg));
	cfg = macaudio_j413_cfg;
	cfg.safe_vol = 0;
	KUNIT_EXPECT_FALSE(test, macaudio_speakers_allowed(&cfg));
	/* v2-only without safe_vol requires a digital mute-floor amp without fixed ceiling */
	cfg = macaudio_j700_cfg;
	cfg.safe_vol = 0;
	cfg.spk_v2_only = true;
	KUNIT_EXPECT_FALSE(test, macaudio_speakers_allowed(&cfg));
	cfg = macaudio_j716_cfg;
	cfg.spk_fixed_ceiling = true;
	KUNIT_EXPECT_FALSE(test, macaudio_speakers_allowed(&cfg));
	cfg = macaudio_j413_cfg;
	cfg.speakers = SPKR_NONE;
	KUNIT_EXPECT_FALSE(test, macaudio_speakers_allowed(&cfg));
	cfg = macaudio_j413_cfg;
	cfg.amp = AMP_NONE;
	KUNIT_EXPECT_FALSE(test, macaudio_speakers_allowed(&cfg));
	/* An amp the driver cannot hold at a safe level */
	cfg = macaudio_j413_cfg;
	cfg.amp = AMP_SSM3515;
	KUNIT_EXPECT_FALSE(test, macaudio_speakers_allowed(&cfg));
}

/* Without sense, only a lease lifts the amps, and only to safe_vol */
static void macaudio_admission_fixed_ceiling_is_lease_only(struct kunit *test)
{
	struct macaudio_platform_cfg cfg = macaudio_j813_cfg;

	/* A protection daemon unlocks the J813's amps to 0 dB */
	KUNIT_EXPECT_FALSE(test, macaudio_spk_lease_only(&cfg));
	KUNIT_EXPECT_EQ(test, macaudio_sn012776_vlimit(&cfg, false, false), 1);
	KUNIT_EXPECT_EQ(test, macaudio_sn012776_vlimit(&cfg, true, false), SN012776_0DB);

	cfg.safe_vol = -16;
	cfg.spk_fixed_ceiling = true;
	KUNIT_EXPECT_TRUE(test, macaudio_spk_lease_only(&cfg));
	KUNIT_EXPECT_EQ(test, macaudio_sn012776_vlimit(&cfg, false, false), 1);
	KUNIT_EXPECT_EQ(test, macaudio_sn012776_vlimit(&cfg, true, false), 1);
	KUNIT_EXPECT_EQ(test, macaudio_sn012776_vlimit(&cfg, false, true), 1);
	KUNIT_EXPECT_EQ(test, macaudio_sn012776_vlimit(&cfg, true, true), SN012776_DB(-16));

	/* v2-only with sense: only a lease lifts the amps, to 0 dB */
	KUNIT_EXPECT_TRUE(test, macaudio_spk_lease_only(&macaudio_j716_cfg));
	KUNIT_EXPECT_EQ(test, macaudio_sn012776_vlimit(&macaudio_j716_cfg, false, false), 1);
	KUNIT_EXPECT_EQ(test, macaudio_sn012776_vlimit(&macaudio_j716_cfg, true, false), 1);
	KUNIT_EXPECT_EQ(test, macaudio_sn012776_vlimit(&macaudio_j716_cfg, false, true), 1);
	KUNIT_EXPECT_EQ(test, macaudio_sn012776_vlimit(&macaudio_j716_cfg, true, true),
			SN012776_0DB);
}

static struct kunit_case macaudio_admission_cases[] = {
	KUNIT_CASE(macaudio_admission_idle_failure),
	KUNIT_CASE(macaudio_admission_needs_a_safe_level),
	KUNIT_CASE(macaudio_admission_fixed_ceiling_is_lease_only),
	{}
};

static struct kunit_suite macaudio_admission_suite = {
	.name = "apple-speaker-admission",
	.test_cases = macaudio_admission_cases,
};
kunit_test_suite(macaudio_admission_suite);
