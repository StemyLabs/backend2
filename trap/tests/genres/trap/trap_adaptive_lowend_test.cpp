// Unit tests for Phase 5 adaptive deep-sub extension decision helper.
#include "stemy/dsp/low_end_control.h"
#include "stemy/genres/trap/trap_adaptive_engine.h"
#include "stemy/genres/trap/trap_adaptive_lowend.h"
#include "stemy/genres/trap/trap_mastering_engine.h"
#include "trap_test_signals.h"

#include <cmath>
#include <gtest/gtest.h>

namespace t = stemy::test::trap;
using namespace stemy::genres::trap;

namespace {

TrapParameters enabled_params() {
  auto p = TrapParameters::make_dev_defaults();
  p.enable_adaptive_sub_extension = true;
  return p;
}

/// Experience-like mid-808 thin sub (Phase 4 decision snapshot).
TrapMetrics experience_like_metrics() {
  TrapMetrics m;
  m.sample_rate = 48000;
  m.lufs_i = -19.75;
  m.share_sub_20_45 = 0.010286544103822234;
  m.share_808_45_70 = 0.4151192764708312;
  m.low_crest_db = 12.385860975675378;
  m.kick_sub_coincidence = 0.4560669456066946;
  m.near_peak_frame_ratio = 0.001990049751243781;
  m.crest_db = 18.24;
  m.psr_db = 14.04;
  return m;
}

TrapClassification open_mid808() {
  TrapClassification c;
  c.state = SourceState::OpenPremaster;
  c.band_808 = Band808::Mid808;
  c.deep_sub_fraction = 0.02418054386262699;
  c.lossy = false;
  return c;
}

}  // namespace

TEST(TrapAdaptiveLowend, FeatureOffLeavesShelfDisabled) {
  auto p = TrapParameters::make_dev_defaults();
  ASSERT_FALSE(p.enable_adaptive_sub_extension);
  const auto d = decide_adaptive_sub_extension(experience_like_metrics(), open_mid808(), p);
  EXPECT_FALSE(d.activate);
  EXPECT_DOUBLE_EQ(d.amount_db, 0.0);
}

TEST(TrapAdaptiveLowend, ExperienceLikeActivatesNearPhase4Amount) {
  const auto d =
      decide_adaptive_sub_extension(experience_like_metrics(), open_mid808(), enabled_params());
  ASSERT_TRUE(d.activate);
  EXPECT_NEAR(d.amount_db, 0.685709, 0.05);
  EXPECT_GE(d.amount_db, 0.60);
  EXPECT_LE(d.amount_db, 0.75);
  EXPECT_DOUBLE_EQ(d.shelf_freq_hz, 40.0);
}

TEST(TrapAdaptiveLowend, DeepSubDominantSkips) {
  auto m = experience_like_metrics();
  m.share_sub_20_45 = 0.25;
  m.share_808_45_70 = 0.20;  // deep_frac ≈ 0.556 ≥ 0.35
  auto c = open_mid808();
  c.deep_sub_fraction = m.share_sub_20_45 / (m.share_sub_20_45 + m.share_808_45_70);
  const auto d = decide_adaptive_sub_extension(m, c, enabled_params());
  EXPECT_FALSE(d.activate);
  EXPECT_DOUBLE_EQ(d.amount_db, 0.0);
}

TEST(TrapAdaptiveLowend, MasteredLimitedSkips) {
  auto c = open_mid808();
  c.state = SourceState::MasteredLimited;
  const auto d = decide_adaptive_sub_extension(experience_like_metrics(), c, enabled_params());
  EXPECT_FALSE(d.activate);
}

TEST(TrapAdaptiveLowend, ClippedSkips) {
  auto c = open_mid808();
  c.state = SourceState::Clipped;
  const auto d = decide_adaptive_sub_extension(experience_like_metrics(), c, enabled_params());
  EXPECT_FALSE(d.activate);
}

TEST(TrapAdaptiveLowend, LossySkips) {
  auto c = open_mid808();
  c.lossy = true;
  const auto d = decide_adaptive_sub_extension(experience_like_metrics(), c, enabled_params());
  EXPECT_FALSE(d.activate);
}

TEST(TrapAdaptiveLowend, NeverExceedsCeiling) {
  auto p = enabled_params();
  p.sub_ext_max_db = 1.0;
  p.sub_ext_kick_overlap_scale = 1.0;  // no backoff
  auto m = experience_like_metrics();
  m.share_sub_20_45 = 0.0;
  m.kick_sub_coincidence = 0.0;
  const auto d = decide_adaptive_sub_extension(m, open_mid808(), p);
  ASSERT_TRUE(d.activate);
  EXPECT_LE(d.amount_db, p.sub_ext_max_db + 1e-12);
}

TEST(TrapAdaptiveLowend, KickOverlapBackoffScalesAmount) {
  auto p = enabled_params();
  auto m_lo = experience_like_metrics();
  m_lo.kick_sub_coincidence = 0.20;
  auto m_hi = experience_like_metrics();
  m_hi.kick_sub_coincidence = 0.50;
  const auto a = decide_adaptive_sub_extension(m_lo, open_mid808(), p);
  const auto b = decide_adaptive_sub_extension(m_hi, open_mid808(), p);
  ASSERT_TRUE(a.activate);
  ASSERT_TRUE(b.activate);
  EXPECT_NEAR(b.amount_db / a.amount_db, p.sub_ext_kick_overlap_scale, 1e-9);
}

TEST(TrapAdaptiveLowend, HotPremasterCap) {
  auto c = open_mid808();
  c.state = SourceState::HotPremaster;
  auto m = experience_like_metrics();
  m.kick_sub_coincidence = 0.0;  // maximize raw amount
  m.near_peak_frame_ratio = 0.0;
  const auto d = decide_adaptive_sub_extension(m, c, enabled_params());
  ASSERT_TRUE(d.activate);
  EXPECT_LE(d.amount_db, 0.50 + 1e-12);
}

TEST(TrapAdaptiveLowend, MinAmountDisables) {
  auto p = enabled_params();
  p.sub_ext_max_db = 0.10;  // forces tiny amount below default min 0.15
  p.sub_ext_min_amount_db = 0.15;
  auto m = experience_like_metrics();
  m.kick_sub_coincidence = 0.0;
  // validate rejects hot_cap > max_db; keep hot_cap ≤ max
  p.sub_ext_hot_cap_db = 0.10;
  ASSERT_TRUE(p.validate());
  const auto d = decide_adaptive_sub_extension(m, open_mid808(), p);
  EXPECT_FALSE(d.activate);
}

TEST(TrapAdaptiveLowend, EngineWiresShelfWhenEnabled) {
  TrapDecision d;
  auto p = enabled_params();
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(experience_like_metrics(), open_mid808(), p, d));
  EXPECT_TRUE(d.low_end.shelf_enabled);
  EXPECT_NEAR(d.low_end.shelf_gain_db, 0.685709, 0.05);
  EXPECT_DOUBLE_EQ(d.low_end.shelf_freq_hz, 40.0);
  bool noted = false;
  for (const auto& n : d.notes) {
    if (n.find("adaptive_sub_ext: ACTIVATE") != std::string::npos) noted = true;
  }
  EXPECT_TRUE(noted);
}

TEST(TrapAdaptiveLowend, EngineDefaultOffKeepsShelfDisabled) {
  TrapDecision d;
  auto p = TrapParameters::make_dev_defaults();
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(experience_like_metrics(), open_mid808(), p, d));
  EXPECT_FALSE(d.low_end.shelf_enabled);
  EXPECT_DOUBLE_EQ(d.low_end.shelf_gain_db, 0.0);
}

TEST(TrapAdaptiveLowend, HpfAndShelfPrepareTogether) {
  stemy::dsp::LowEndControlParams lp;
  lp.enabled = true;
  lp.highpass_enabled = true;
  lp.highpass_freq_hz = 20.0;
  lp.highpass_q = 0.7071;
  lp.shelf_enabled = true;
  lp.shelf_freq_hz = 40.0;
  lp.shelf_q = 0.707;
  lp.shelf_gain_db = 1.0;
  stemy::dsp::LowEndControl lec;
  ASSERT_TRUE(lec.prepare(48000, lp));
  auto buf = t::open_premaster(48000, 1.0);
  ASSERT_TRUE(lec.process(buf));
  ASSERT_TRUE(buf.validate_finite());
}

TEST(TrapAdaptiveLowend, MasteredSyntheticNeverEnablesShelf) {
  auto b = t::mastered_input(48000, 4.0);
  auto p = enabled_params();
  p.search_max_candidates = 12;
  TrapMasteringStats s;
  stemy::audio::AudioFormat f;
  f.sample_rate = 48000;
  f.channel_count = 2;
  ASSERT_TRUE(TrapMasteringEngine{}.process_buffer(b, f, p, s));
  EXPECT_EQ(s.classification.state, SourceState::MasteredLimited);
  EXPECT_FALSE(s.final_decision.low_end.shelf_enabled);
  EXPECT_DOUBLE_EQ(s.final_decision.low_end.shelf_gain_db, 0.0);
}

TEST(TrapAdaptiveLowend, ParamValidateRejectsBadRanges) {
  {
    auto p = TrapParameters::make_dev_defaults();
    p.sub_ext_max_db = 1.5;
    EXPECT_FALSE(p.validate());
  }
  {
    auto p = TrapParameters::make_dev_defaults();
    p.sub_ext_shelf_hz = 5.0;
    EXPECT_FALSE(p.validate());
  }
  {
    auto p = TrapParameters::make_dev_defaults();
    p.sub_ext_deep_frac_full = 0.40;
    p.sub_ext_max_deep_fraction = 0.35;
    EXPECT_FALSE(p.validate());
  }
}
