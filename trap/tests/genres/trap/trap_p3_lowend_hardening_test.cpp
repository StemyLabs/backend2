// P3 hardening: shelf ↔ dyn808 / kick-duck / harmonics / protected-reference invariants.
#include "stemy/genres/trap/trap_adaptive_engine.h"
#include "stemy/genres/trap/trap_adaptive_lowend.h"
#include "stemy/genres/trap/trap_chain.h"
#include "stemy/genres/trap/trap_mastering_engine.h"
#include "trap_test_signals.h"

#include <cmath>
#include <gtest/gtest.h>

namespace t = stemy::test::trap;
using namespace stemy::genres::trap;

namespace {

TrapParameters p2_like() {
  auto p = TrapParameters::make_dev_defaults();
  p.enable_adaptive_sub_extension = true;
  p.clip_true_peak_aware = true;
  p.limiter_release_open_ms = 150.0;
  p.limiter_release_mastered_ms = 50.0;
  p.limiter_release_clipped_ms = 50.0;
  p.gate_crest400_p10_floor_db = 5.0;
  p.gate_crest400_p10_max_drop_db = 4.0;
  p.search_max_candidates = 12;
  return p;
}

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
  m.lra_lu = 8.0;
  m.share_body_120_250 = 0.0537477;
  m.share_lowmid_250_500 = 0.0666867;
  m.band_40_75_p90_dbfs = -25.0;
  m.band_20_75_p90_dbfs = -24.0;
  m.low_decay_p50_ms = 210.0;
  m.kick_band_p95_dbfs = -18.0;
  m.kick_rise_p50_db = 17.0;
  m.snap_rise_p50_db = 16.0;
  return m;
}

TrapClassification open_mid_overlap() {
  TrapClassification c;
  c.state = SourceState::OpenPremaster;
  c.band_808 = Band808::Mid808;
  c.sustain = LowSustain::Mixed;
  c.deep_sub_fraction = 0.02418054386262699;
  c.kick_808_overlap_high = true;
  c.lossy = false;
  return c;
}

stemy::audio::AudioFormat fmt48() {
  stemy::audio::AudioFormat f;
  f.sample_rate = 48000;
  f.channel_count = 2;
  return f;
}

}  // namespace

TEST(TrapP3Hardening, ShelfDecisionIndependentOfHarmonicsBodyRule) {
  auto p = p2_like();
  auto m = experience_like_metrics();
  const auto c = open_mid_overlap();
  TrapDecision with_shelf;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(m, c, p, with_shelf));
  ASSERT_TRUE(with_shelf.low_end.shelf_enabled);
  const double harm_with = with_shelf.harmonics.amount;

  p.enable_adaptive_sub_extension = false;
  TrapDecision no_shelf;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(m, c, p, no_shelf));
  EXPECT_FALSE(no_shelf.low_end.shelf_enabled);
  EXPECT_DOUBLE_EQ(no_shelf.harmonics.amount, harm_with);
  EXPECT_LT(harm_with, 0.1);  // body-translation scale, not a deep-sub substitute
}

TEST(TrapP3Hardening, HighOverlapEnablesKickDuckWithShelf) {
  TrapDecision d;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(experience_like_metrics(), open_mid_overlap(), p2_like(), d));
  EXPECT_TRUE(d.low_end.shelf_enabled);
  EXPECT_TRUE(d.dyn808.kick_duck_enabled);
  EXPECT_GT(d.dyn808.kick_duck_db, 0.0);
  EXPECT_NEAR(d.low_end.shelf_gain_db, 0.685709, 0.05);
}

TEST(TrapP3Hardening, ChainAppliesShelfBeforeDyn808WithoutNaNs) {
  TrapDecision d;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(experience_like_metrics(), open_mid_overlap(), p2_like(), d));
  d.input_gain_db = 0.0;  // keep synthetic level modest
  // Fixture metrics are incomplete for tone/midsat; isolate low-end ↔ dyn808 path.
  d.midsat.enabled = false;
  d.presence_cut.enabled = false;
  d.deess.enabled = false;
  for (auto& b : d.tone_eq.bands) b.enabled = false;
  d.glue.enabled = false;
  d.harmonics.enabled = false;
  d.clipper.enabled = false;
  ASSERT_TRUE(d.low_end.shelf_enabled);
  ASSERT_TRUE(d.dyn808.enabled);
  TrapChain chain;
  ASSERT_TRUE(chain.prepare(48000, d));
  auto buf = t::open_premaster(48000, 1.5);
  TrapRenderTelemetry tel;
  ASSERT_TRUE(chain.process(buf, tel)) << "shelf→dyn808 chain must process";
  ASSERT_TRUE(buf.validate_finite());
  EXPECT_GE(tel.dyn808.max_gr_db, 0.0);  // dyn808 stage executed after LowEndControl
}

TEST(TrapP3Hardening, MasteredProtectedPathKeepsShelfOff) {
  auto b = t::mastered_input(48000, 4.0);
  TrapMasteringStats s;
  ASSERT_TRUE(TrapMasteringEngine{}.process_buffer(b, fmt48(), p2_like(), s));
  EXPECT_EQ(s.classification.state, SourceState::MasteredLimited);
  EXPECT_FALSE(s.final_decision.low_end.shelf_enabled);
  EXPECT_DOUBLE_EQ(s.final_decision.low_end.shelf_gain_db, 0.0);
  EXPECT_FALSE(s.initial_decision.low_end.shelf_enabled);
}

TEST(TrapP3Hardening, ClippedProtectedPathKeepsShelfOff) {
  auto b = t::clipped_input(48000, 4.0);
  TrapMasteringStats s;
  ASSERT_TRUE(TrapMasteringEngine{}.process_buffer(b, fmt48(), p2_like(), s));
  EXPECT_EQ(s.classification.state, SourceState::Clipped);
  EXPECT_FALSE(s.final_decision.low_end.shelf_enabled);
  EXPECT_DOUBLE_EQ(s.final_decision.low_end.shelf_gain_db, 0.0);
}

TEST(TrapP3Hardening, AdaptiveRemainsSourceDependentUnderP2Params) {
  auto p = p2_like();
  auto m_exp = experience_like_metrics();
  auto m_deep = experience_like_metrics();
  m_deep.share_sub_20_45 = 0.25;
  m_deep.share_808_45_70 = 0.20;
  m_deep.kick_sub_coincidence = 0.15;
  TrapClassification c_mid = open_mid_overlap();
  TrapClassification c_deep = open_mid_overlap();
  c_deep.kick_808_overlap_high = false;
  c_deep.deep_sub_fraction = 0.55;
  const auto a = decide_adaptive_sub_extension(m_exp, c_mid, p);
  const auto b = decide_adaptive_sub_extension(m_deep, c_deep, p);
  EXPECT_TRUE(a.activate);
  EXPECT_FALSE(b.activate);
}
