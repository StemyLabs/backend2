// Trap metrics, source classifier, adaptive decisions, gates and remedies.
#include "stemy/analysis/analysis_pipeline.h"
#include "stemy/genres/trap/trap_adaptive_engine.h"
#include "stemy/genres/trap/trap_classifier.h"
#include "stemy/genres/trap/trap_gates.h"
#include "stemy/genres/trap/trap_metrics.h"
#include "trap_test_signals.h"

#include <algorithm>
#include <gtest/gtest.h>

namespace t = stemy::test::trap;
using namespace stemy::genres::trap;
using stemy::audio::AudioBuffer;

namespace {

TrapMetrics measure(const AudioBuffer& b, std::uint32_t sr) {
  stemy::audio::AudioFormat fmt;
  fmt.sample_rate = sr;
  fmt.channel_count = 2;
  stemy::analysis::AnalysisResult r;
  EXPECT_TRUE(stemy::analysis::AnalysisPipeline{}.run(b, fmt, r));
  TrapMetrics m;
  const auto p = TrapParameters::make_dev_defaults();
  EXPECT_TRUE(compute_trap_metrics(b, sr, r, p.lossy_min_step_db, p.lossy_min_depth_db, m));
  return m;
}

/// Metrics describing an open, dark, sustained split-808 premaster.
TrapMetrics open_metrics() {
  TrapMetrics m;
  m.sample_rate = 48000;
  m.lufs_i = -19.7;
  m.true_peak_dbtp = -3.9;
  m.sample_peak_dbfs = -4.0;
  m.crest_db = 16.2;
  m.psr_db = 12.7;
  m.plr_db = 15.8;
  m.lra_lu = 10.1;
  m.near_peak_frame_ratio = 0.004;
  m.flat_top_runs_per_min = 0.0;
  m.share_sub_20_45 = 0.35;
  m.share_808_45_70 = 0.35;
  m.share_body_120_250 = 0.045;
  m.share_lowmid_250_500 = 0.03;
  m.share_air_8k_16k = 0.004;
  m.low_decay_p50_ms = 640.0;
  m.kick_sub_coincidence = 0.06;
  m.lf_correlation = 0.99;
  m.presence_vs_lowmid_p50_db = -4.3;
  m.sibilance_share_p95 = 0.07;
  m.band_20_75_p90_dbfs = -22.0;
  m.rms400_p90_dbfs = -17.0;
  m.presence_p95_dbfs = -40.0;
  m.sibilance_p95_dbfs = -45.0;
  return m;
}

}  // namespace

// ---------------- Metrics on synthetic material ----------------

class TrapMetricsRate : public ::testing::TestWithParam<std::uint32_t> {};

TEST_P(TrapMetricsRate, DetectsClippingAndDensity) {
  const std::uint32_t sr = GetParam();
  const auto open = measure(t::open_premaster(sr, 10.0), sr);
  const auto clipped = measure(t::clipped_input(sr, 10.0), sr);
  const auto mastered = measure(t::mastered_input(sr, 10.0), sr);
  EXPECT_EQ(open.flat_top_runs, 0);
  EXPECT_EQ(mastered.flat_top_runs, 0);  // limiter-pinned crests are not flattened runs
  EXPECT_GT(clipped.flat_top_runs_per_min, 100.0);
  EXPECT_GT(mastered.near_peak_frame_ratio, open.near_peak_frame_ratio);
  EXPECT_LT(mastered.plr_db, open.plr_db);
  EXPECT_LT(mastered.crest400_p50_db, open.crest400_p50_db);
  EXPECT_GT(open.lra_lu, 3.0);  // quieter first half
}

TEST_P(TrapMetricsRate, Locates808BandAndSustain) {
  const std::uint32_t sr = GetParam();
  const auto deep = t::make_808(10.0, sr, 34.0, 0.8, 1.0, 0.5);
  const auto mid = t::make_808(10.0, sr, 58.0, 0.08, 0.25, 0.5);
  const auto md = measure(t::mix({&deep}, 0.0f), sr);
  const auto mm = measure(t::mix({&mid}, 0.0f), sr);
  EXPECT_GT(md.share_sub_20_45, md.share_808_45_70);
  EXPECT_GT(mm.share_808_45_70, mm.share_sub_20_45);
  EXPECT_NEAR(md.low_peak_hz, 34.0, 4.0);
  EXPECT_NEAR(mm.low_peak_hz, 58.0, 4.0);
  EXPECT_GT(md.low_decay_p50_ms, mm.low_decay_p50_ms);
  const auto p = TrapParameters::make_dev_defaults();
  EXPECT_EQ(classify_trap_source(md, p).band_808, Band808::DeepSub);
  EXPECT_EQ(classify_trap_source(mm, p).band_808, Band808::Mid808);
  EXPECT_EQ(classify_trap_source(md, p).sustain, LowSustain::Sustained);
  EXPECT_EQ(classify_trap_source(mm, p).sustain, LowSustain::Rhythmic);
}

TEST_P(TrapMetricsRate, MeasuresKick808OverlapAndSibilance) {
  const std::uint32_t sr = GetParam();
  const auto b808 = t::make_808(10.0, sr, 55.0, 0.15, 0.5, 0.4);
  const auto kick_on = t::make_kick(10.0, sr, 0.5, 0.5);
  const auto kick_off = t::make_kick(10.0, sr, 0.5, 0.5, 0.25);
  const auto together = measure(t::mix({&b808, &kick_on}, 0.0f), sr);
  const auto apart = measure(t::mix({&b808, &kick_off}, 0.0f), sr);
  EXPECT_GT(together.kick_sub_coincidence, apart.kick_sub_coincidence);

  const auto dry = t::make_vocal(10.0, sr, 0.3, 0.0, 0.0);
  const auto sib = t::make_vocal(10.0, sr, 0.3, 0.5, 1.0);
  EXPECT_GT(measure(t::mix({&sib}, 0.0f), sr).sibilance_share_p95,
            4.0 * measure(t::mix({&dry}, 0.0f), sr).sibilance_share_p95);
}

INSTANTIATE_TEST_SUITE_P(Rates, TrapMetricsRate, ::testing::Values(44100u, 48000u));

TEST(TrapMetrics, LossyCutoffDetectedOnlyForCodecStyleBrickWall) {
  const std::uint32_t sr = 44100;
  // Broadband noise brick-walled at ~16.5 kHz (cascaded low-passes).
  AudioBuffer noise = t::mix({}, 0.0f);
  {
    t::Lcg rng(5);
    noise.resize(static_cast<std::size_t>(10.0 * sr), 2);
    BandFilter f[4];
    for (auto& x : f) x.prepare(sr, 0.0, 16500.0);
    for (std::size_t i = 0; i < noise.frame_count(); ++i) {
      float y = 0.2f * rng.next();
      for (auto& x : f) y = x.process(y);
      noise.at(i, 0) = noise.at(i, 1) = y;
    }
  }
  const auto m = measure(noise, sr);
  EXPECT_TRUE(m.lossy_cutoff_detected);
  EXPECT_GE(m.hf_cutoff_hz, 16000.0);
  EXPECT_LE(m.hf_cutoff_hz, 18000.0);

  // Plain full-band noise at 48 kHz (converter-style roll-off only) → not lossy.
  AudioBuffer wide(static_cast<std::size_t>(10.0 * 48000), 2);
  t::Lcg rng(9);
  for (std::size_t i = 0; i < wide.frame_count(); ++i) wide.at(i, 0) = wide.at(i, 1) = 0.2f * rng.next();
  EXPECT_FALSE(measure(wide, 48000).lossy_cutoff_detected);
}

// ---------------- Classifier (measurable properties only) ----------------

TEST(TrapClassifier, StatesFollowMeasuredProperties) {
  const auto p = TrapParameters::make_dev_defaults();
  auto m = open_metrics();
  EXPECT_EQ(classify_trap_source(m, p).state, SourceState::OpenPremaster);

  auto hot = m;
  hot.lufs_i = -12.5;
  hot.plr_db = 14.0;
  hot.near_peak_frame_ratio = 0.02;
  hot.lra_lu = 8.0;
  EXPECT_EQ(classify_trap_source(hot, p).state, SourceState::HotPremaster);

  auto mastered = m;
  mastered.lufs_i = -8.8;
  mastered.plr_db = 11.2;
  mastered.near_peak_frame_ratio = 0.33;
  EXPECT_EQ(classify_trap_source(mastered, p).state, SourceState::MasteredLimited);

  auto clipped = mastered;  // clipping takes priority over mastered
  clipped.flat_top_runs_per_min = 9.9;
  clipped.flat_top_runs = 20;
  clipped.sample_peak_dbfs = -0.16;
  EXPECT_EQ(classify_trap_source(clipped, p).state, SourceState::Clipped);

  auto quiet_dense = m;  // quiet but already squashed → OTHER, not OPEN
  quiet_dense.crest_db = 9.0;
  quiet_dense.psr_db = 8.0;
  EXPECT_EQ(classify_trap_source(quiet_dense, p).state, SourceState::Other);
}

TEST(TrapClassifier, VocalToneAndFlags) {
  const auto p = TrapParameters::make_dev_defaults();
  auto m = open_metrics();
  EXPECT_EQ(classify_trap_source(m, p).vocal_tone, VocalTone::Dark);
  m.presence_vs_lowmid_p50_db = -1.4;
  EXPECT_EQ(classify_trap_source(m, p).vocal_tone, VocalTone::Bright);
  m.presence_vs_lowmid_p50_db = -2.3;
  m.sibilance_share_p95 = 0.31;
  EXPECT_EQ(classify_trap_source(m, p).vocal_tone, VocalTone::Bright);
  m.sibilance_share_p95 = 0.07;
  EXPECT_EQ(classify_trap_source(m, p).vocal_tone, VocalTone::Neutral);

  m.kick_sub_coincidence = 0.34;
  m.lf_correlation = 0.8;
  m.lossy_cutoff_detected = true;
  m.hf_cutoff_hz = 17000.0;
  const auto c = classify_trap_source(m, p);
  EXPECT_TRUE(c.kick_808_overlap_high);
  EXPECT_TRUE(c.wide_low_end);
  EXPECT_TRUE(c.lossy);
  EXPECT_DOUBLE_EQ(c.usable_bandwidth_hz, 17000.0);
}

// ---------------- Adaptive decisions ----------------

TEST(TrapAdaptive, OpenPremasterGetsSearchWindowNotTarget) {
  const auto p = TrapParameters::make_dev_defaults();
  const auto m = open_metrics();
  TrapDecision d;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(m, classify_trap_source(m, p), p, d));
  EXPECT_NEAR(d.base_gain_db, p.search_floor_lufs - m.lufs_i, 1e-9);
  EXPECT_NEAR(d.max_gain_db, p.search_ceiling_lufs - m.lufs_i, 1e-9);
  EXPECT_TRUE(d.glue.enabled);          // open, LRA 10, PSR 12.7
  EXPECT_EQ(d.clip_level, p.clip_start_level_open);
  EXPECT_DOUBLE_EQ(d.limiter.ceiling_dbfs, p.tp_ceiling_dbtp + p.limiter_ceiling_offset_db);
  EXPECT_TRUE(d.limiter.true_peak_aware);
}

TEST(TrapAdaptive, NoFixed808CutEvenWithHeavyBass) {
  const auto p = TrapParameters::make_dev_defaults();
  auto m = open_metrics();
  m.share_sub_20_45 = 0.6;
  m.share_808_45_70 = 0.25;  // bass-body ≫ Hip-Hop's 0.70 "extreme" threshold
  TrapDecision d;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(m, classify_trap_source(m, p), p, d));
  EXPECT_FALSE(d.low_end.shelf_enabled);
  EXPECT_DOUBLE_EQ(d.low_end.shelf_gain_db, 0.0);
  EXPECT_LE(d.low_end.highpass_freq_hz, 20.0);
  EXPECT_TRUE(d.dyn808.enabled);  // dynamic control only, above a measured threshold
}

TEST(TrapAdaptive, Uses808BandAndDecayDrivenRelease) {
  const auto p = TrapParameters::make_dev_defaults();
  auto m = open_metrics();
  m.share_sub_20_45 = 0.6, m.share_808_45_70 = 0.1, m.band_20_50_p90_dbfs = -20.0;
  TrapDecision deep;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(m, classify_trap_source(m, p), p, deep));
  EXPECT_DOUBLE_EQ(deep.dyn808.lo_hz, 20.0);
  EXPECT_DOUBLE_EQ(deep.dyn808.hi_hz, 50.0);
  EXPECT_DOUBLE_EQ(deep.dyn808.threshold_dbfs, -20.0 + p.dyn808_threshold_rel_db);

  m.share_sub_20_45 = 0.1, m.share_808_45_70 = 0.6, m.low_decay_p50_ms = 100.0;
  TrapDecision mid;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(m, classify_trap_source(m, p), p, mid));
  EXPECT_DOUBLE_EQ(mid.dyn808.lo_hz, 40.0);
  EXPECT_DOUBLE_EQ(mid.dyn808.hi_hz, 75.0);
  EXPECT_LT(mid.dyn808.release_ms, deep.dyn808.release_ms);  // shorter decay → shorter release
  EXPECT_LT(mid.dyn808.max_gr_db, deep.dyn808.max_gr_db);    // rhythmic → gentler
}

TEST(TrapAdaptive, HarmonicsFollowBodyAndLowMid) {
  const auto p = TrapParameters::make_dev_defaults();
  auto m = open_metrics();
  m.share_body_120_250 = 0.10;  // already has body
  TrapDecision d;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(m, classify_trap_source(m, p), p, d));
  EXPECT_FALSE(d.harmonics.enabled);

  m.share_body_120_250 = 0.02;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(m, classify_trap_source(m, p), p, d));
  const double thin = d.harmonics.amount;
  EXPECT_GT(thin, 0.0);
  m.share_lowmid_250_500 = 0.10;  // low-mid already heavy → halve
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(m, classify_trap_source(m, p), p, d));
  EXPECT_NEAR(d.harmonics.amount, 0.5 * thin, 1e-9);
}

TEST(TrapAdaptive, VocalPresenceDirectionDependsOnSource) {
  const auto p = TrapParameters::make_dev_defaults();
  auto dark = open_metrics();
  TrapDecision d;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(dark, classify_trap_source(dark, p), p, d));
  EXPECT_GT(d.presence_lift_db, 0.0);
  EXPECT_FALSE(d.deess.enabled);

  auto bright = open_metrics();
  bright.presence_vs_lowmid_p50_db = -1.4;
  bright.sibilance_share_p95 = 0.31;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(bright, classify_trap_source(bright, p), p, d));
  EXPECT_DOUBLE_EQ(d.presence_lift_db, 0.0);
  EXPECT_FALSE(d.tone_eq.bands[0].enabled);
  EXPECT_TRUE(d.presence_cut.enabled);
  EXPECT_TRUE(d.deess.enabled);
}

TEST(TrapAdaptive, LossySourceGetsNoAirAndBandLimitedCharacter) {
  const auto p = TrapParameters::make_dev_defaults();
  auto m = open_metrics();
  TrapDecision clean;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(m, classify_trap_source(m, p), p, clean));
  EXPECT_GT(clean.air_gain_db, 0.0);  // dark, very little air, full bandwidth

  m.lossy_cutoff_detected = true;
  m.hf_cutoff_hz = 12000.0;
  TrapDecision lossy;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(m, classify_trap_source(m, p), p, lossy));
  EXPECT_DOUBLE_EQ(lossy.air_gain_db, 0.0);
  EXPECT_FALSE(lossy.tone_eq.bands[1].enabled);
  EXPECT_LE(lossy.midsat.protect_hz, 0.5 * 12000.0 + 1e-9);
  EXPECT_LT(lossy.midsat.hi_hz, lossy.midsat.protect_hz);
}

TEST(TrapAdaptive, ProtectedStatesAreBoundedAndLighter) {
  const auto p = TrapParameters::make_dev_defaults();
  auto m = open_metrics();
  m.lufs_i = -8.8, m.plr_db = 11.2, m.near_peak_frame_ratio = 0.33, m.true_peak_dbtp = 2.4;
  TrapDecision mastered;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(m, classify_trap_source(m, p), p, mastered));
  EXPECT_DOUBLE_EQ(mastered.base_gain_db, 0.0);
  EXPECT_DOUBLE_EQ(mastered.max_gain_db, p.mastered_max_extra_db);
  EXPECT_FALSE(mastered.glue.enabled);
  EXPECT_LE(mastered.clip_max_level, p.clip_max_level_mastered);

  auto c = m;
  c.flat_top_runs_per_min = 340.0, c.flat_top_runs = 680, c.sample_peak_dbfs = -0.16;
  TrapDecision clipped;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(c, classify_trap_source(c, p), p, clipped));
  EXPECT_EQ(clipped.clip_max_level, 0);  // heavily clipped → no extra clipping
  EXPECT_FALSE(clipped.clipper.enabled);
  c.flat_top_runs_per_min = 9.9, c.flat_top_runs = 20;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(c, classify_trap_source(c, p), p, clipped));
  EXPECT_EQ(clipped.clip_max_level, p.clip_max_level_clipped);

  TrapDecision open;
  const auto o = open_metrics();
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(o, classify_trap_source(o, p), p, open));
  EXPECT_LT(clipped.midsat.mix, open.midsat.mix);
  EXPECT_LT(mastered.dyn808.max_gr_db, open.dyn808.max_gr_db);
}

TEST(TrapAdaptive, TransientRestoreOnlyCompensatesLossAndBacksOffWhenStrong) {
  // No loss (or within tolerance) → nothing.
  EXPECT_DOUBLE_EQ(compute_restore_db(0.0, 12.0, 0.3, 2.0, 16.0, 20.0), 0.0);
  EXPECT_DOUBLE_EQ(compute_restore_db(0.25, 12.0, 0.3, 2.0, 16.0, 20.0), 0.0);
  // Moderate loss on an average source → loss minus tolerance.
  EXPECT_NEAR(compute_restore_db(1.3, 12.0, 0.3, 2.0, 16.0, 20.0), 1.0, 1e-12);
  // Never exceeds the cap.
  EXPECT_DOUBLE_EQ(compute_restore_db(5.0, 12.0, 0.3, 2.0, 16.0, 20.0), 2.0);
  // Same loss, progressively stronger source transients → less restore, then none.
  const double avg = compute_restore_db(1.3, 12.0, 0.3, 2.0, 16.0, 20.0);
  const double strong = compute_restore_db(1.3, 18.0, 0.3, 2.0, 16.0, 20.0);
  const double very = compute_restore_db(1.3, 21.0, 0.3, 2.0, 16.0, 20.0);
  EXPECT_LT(strong, avg);
  EXPECT_GT(strong, 0.0);
  EXPECT_DOUBLE_EQ(very, 0.0);
}

// ---------------- Gates and remedies ----------------

TEST(TrapGates, AttributeFailuresToResponsibleStages) {
  const auto p = TrapParameters::make_dev_defaults();
  const auto m = open_metrics();
  const auto cls = classify_trap_source(m, p);
  TrapDecision d;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(m, cls, p, d));
  TrapMetrics out = m;
  out.true_peak_dbtp = -1.0, out.psr_db = 8.0, out.crest400_p10_db = 8.0;
  TrapRenderTelemetry tel;
  tel.safety.limiter_p95_gr_while_active_db = 4.0;
  TrapDelta delta;
  delta.low_pumping_db = 3.0;
  delta.lowmid_growth_db = 2.5;
  auto fails = evaluate_trap_gates({m, out, delta, tel, cls, d, p});
  auto find = [&](const std::string& g) {
    for (const auto& f : fails) if (f.gate == g) return f;
    return GateResult{};
  };
  ASSERT_EQ(find("limiter_p95_gr").remedies.front(), Remedy::ClipperDeeper);
  ASSERT_EQ(find("low_pumping").remedies.front(), Remedy::Dyn808Down);
  ASSERT_EQ(find("lowmid_growth").remedies.front(), Remedy::HarmonicsDown);
  EXPECT_EQ(find("true_peak").gate, "");  // TP within ceiling

  out.true_peak_dbtp = -0.5;
  fails = evaluate_trap_gates({m, out, delta, tel, cls, d, p});
  EXPECT_TRUE(find("true_peak").hard);
}

TEST(TrapGates, LocalTransientAwareOmitsClipperDeeperOnLimiterStress) {
  // Round 8: same lim thresholds; remedies become StopGain-only (no deepen).
  auto p = TrapParameters::make_dev_defaults();
  p.search_local_transient_aware = true;
  const auto m = open_metrics();
  const auto cls = classify_trap_source(m, p);
  TrapDecision d;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(m, cls, p, d));
  TrapMetrics out = m;
  out.true_peak_dbtp = -1.0;
  out.psr_db = 8.0;
  out.crest400_p10_db = 8.0;
  TrapRenderTelemetry tel;
  tel.safety.limiter_avg_gr_while_active_db = p.gate_limiter_avg_gr_db + 0.2;
  TrapDelta delta;
  const auto fails = evaluate_trap_gates({m, out, delta, tel, cls, d, p});
  const GateResult* lim = nullptr;
  for (const auto& f : fails) {
    if (f.gate == "limiter_avg_gr") lim = &f;
  }
  ASSERT_NE(lim, nullptr);
  ASSERT_FALSE(lim->remedies.empty());
  EXPECT_EQ(lim->remedies.front(), Remedy::StopGain);
  EXPECT_TRUE(std::none_of(lim->remedies.begin(), lim->remedies.end(),
                           [](Remedy r) { return r == Remedy::ClipperDeeper; }));
  // Threshold unchanged vs production default.
  EXPECT_DOUBLE_EQ(lim->limit, TrapParameters::make_dev_defaults().gate_limiter_avg_gr_db);
}

TEST(TrapGates, ProtectedLoudnessGuardAndRelativeFloors) {
  const auto p = TrapParameters::make_dev_defaults();
  auto m = open_metrics();
  m.lufs_i = -8.8, m.plr_db = 11.2, m.near_peak_frame_ratio = 0.33;
  m.true_peak_dbtp = 2.4, m.sample_peak_dbfs = 0.8, m.st_max_lufs = -6.8, m.psr_db = 9.2;
  m.crest400_p10_db = 7.4;
  const auto cls = classify_trap_source(m, p);
  ASSERT_EQ(cls.state, SourceState::MasteredLimited);
  TrapDecision d;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(m, cls, p, d));
  TrapMetrics out = m;
  out.true_peak_dbtp = -1.0, out.psr_db = 5.0, out.crest400_p10_db = 5.0;
  TrapDelta delta;
  delta.lufs_change = -1.2;
  const TrapRenderTelemetry tel;
  const auto fails = evaluate_trap_gates({m, out, delta, tel, cls, d, p});
  bool guard = false, psr = false;
  for (const auto& f : fails) {
    guard |= f.gate == kLoudnessGuardGate;
    psr |= f.gate == "psr_floor";
  }
  EXPECT_TRUE(guard);
  // Input PSR was inflated by overs above the ceiling; the floor accounts for it
  // (−1 − (−6.8) − 1.5 = 4.3 dB), so PSR 5.0 passes on this protected source.
  EXPECT_FALSE(psr);
}

TEST(TrapRemedies, EachRemedyChangesOnlyItsStageAndSaturates) {
  const auto p = TrapParameters::make_dev_defaults();
  const auto m = open_metrics();
  TrapDecision d;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(m, classify_trap_source(m, p), p, d));
  d.kick_restore_cap_db = 1.0;

  auto c = d;
  ASSERT_TRUE(apply_remedy(c, Remedy::ClipperDeeper, p));
  EXPECT_EQ(c.clip_level, d.clip_level + 1);
  EXPECT_LT(c.clipper.ceiling_dbfs, d.clipper.ceiling_dbfs);
  EXPECT_DOUBLE_EQ(c.input_gain_db, d.input_gain_db);  // never touches gain

  c = d;
  while (apply_remedy(c, Remedy::ClipperShallower, p)) {}
  EXPECT_EQ(c.clip_level, 0);
  EXPECT_FALSE(c.clipper.enabled);

  c = d;
  int steps = 0;
  while (apply_remedy(c, Remedy::KickRestoreUp, p)) ++steps;
  EXPECT_DOUBLE_EQ(c.transient.kick_restore_db, 1.0);  // capped
  EXPECT_EQ(steps, 2);

  c = d;
  while (apply_remedy(c, Remedy::Dyn808Down, p)) {}
  EXPECT_FALSE(c.dyn808.enabled);
  EXPECT_EQ(c.harmonics.amount, d.harmonics.amount);

  EXPECT_FALSE(apply_remedy(c, Remedy::StopGain, p));
  EXPECT_FALSE(apply_remedy(c, Remedy::RaiseGain, p));
}

// ---------------- Adaptive subsonic HPF / source-aware release (Phase 3B) ----------------

TEST(TrapAdaptive, SubsonicHpfOnlyWhenSubsonicContentOrDc) {
  const auto p = TrapParameters::make_dev_defaults();
  auto m = open_metrics();
  m.share_below_20hz = 0.0001;  // like the Trap references (≤ 0.013 %)
  m.dc_offset_dbfs = -100.0;
  TrapDecision d;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(m, classify_trap_source(m, p), p, d));
  EXPECT_FALSE(d.low_end.highpass_enabled);

  m.share_below_20hz = 0.02;  // real rumble
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(m, classify_trap_source(m, p), p, d));
  EXPECT_TRUE(d.low_end.highpass_enabled);

  m.share_below_20hz = 0.0001;
  m.dc_offset_dbfs = -40.0;  // DC offset
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(m, classify_trap_source(m, p), p, d));
  EXPECT_TRUE(d.low_end.highpass_enabled);

  auto off = p;
  off.enable_subsonic_hpf = false;  // master switch still wins
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(m, classify_trap_source(m, off), off, d));
  EXPECT_FALSE(d.low_end.highpass_enabled);
}

TEST(TrapMetrics, MeasuresSubsonicShareAndDc) {
  const std::uint32_t sr = 48000;
  auto clean = t::open_premaster(sr, 10.0);
  const auto mc = measure(clean, sr);
  EXPECT_LT(mc.share_below_20hz, 0.005);
  EXPECT_LT(mc.dc_offset_dbfs, -60.0);

  auto rumble = clean;
  for (std::size_t i = 0; i < rumble.frame_count(); ++i) {
    const float r = static_cast<float>(0.15 * std::sin(2.0 * t::kPi * 9.0 * i / sr) + 0.02);
    rumble.at(i, 0) += r;
    rumble.at(i, 1) += r;
  }
  const auto mr = measure(rumble, sr);
  EXPECT_GT(mr.share_below_20hz, 0.005);
  EXPECT_GT(mr.dc_offset_dbfs, -60.0);
  const auto p = TrapParameters::make_dev_defaults();
  TrapDecision d;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(mr, classify_trap_source(mr, p), p, d));
  EXPECT_TRUE(d.low_end.highpass_enabled);
}

TEST(TrapAdaptive, SourceAwareReleaseFallsBackToGlobal) {
  auto p = TrapParameters::make_dev_defaults();
  auto open = open_metrics();
  auto mastered = open_metrics();
  mastered.lufs_i = -8.8, mastered.plr_db = 11.2, mastered.near_peak_frame_ratio = 0.33;
  TrapDecision d;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(open, classify_trap_source(open, p), p, d));
  EXPECT_DOUBLE_EQ(d.limiter.release_ms, p.limiter_release_ms);  // defaults unchanged

  p.limiter_release_open_ms = 150.0;
  p.limiter_release_mastered_ms = 50.0;
  ASSERT_TRUE(p.validate());
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(open, classify_trap_source(open, p), p, d));
  EXPECT_DOUBLE_EQ(d.limiter.release_ms, 150.0);
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(mastered, classify_trap_source(mastered, p), p, d));
  EXPECT_DOUBLE_EQ(d.limiter.release_ms, 50.0);

  p.limiter_release_clipped_ms = 3.0;  // neither 0 nor a valid time
  EXPECT_FALSE(p.validate());
}

// ---------------- Phase 3C: promoted release + source-relative protection ----------------

TEST(TrapAdaptive, PromotedReleaseDefaultsForProtectedStates) {
  const auto p = TrapParameters::make_dev_defaults();
  EXPECT_DOUBLE_EQ(p.limiter_release_mastered_ms, 50.0);
  EXPECT_DOUBLE_EQ(p.limiter_release_clipped_ms, 50.0);
  EXPECT_DOUBLE_EQ(p.limiter_release_open_ms, 0.0);  // open: experiment only
  auto c = open_metrics();
  c.lufs_i = -8.8, c.plr_db = 11.2, c.near_peak_frame_ratio = 0.33;
  c.flat_top_runs_per_min = 9.9, c.flat_top_runs = 20, c.sample_peak_dbfs = -0.16;
  TrapDecision d;
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(c, classify_trap_source(c, p), p, d));
  EXPECT_DOUBLE_EQ(d.limiter.release_ms, 50.0);
  const auto o = open_metrics();
  ASSERT_TRUE(TrapAdaptiveEngine{}.decide(o, classify_trap_source(o, p), p, d));
  EXPECT_DOUBLE_EQ(d.limiter.release_ms, p.limiter_release_ms);
}

TEST(TrapProtection, LossyOrMasteredOrClippedIsProtected) {
  TrapClassification c;
  c.state = SourceState::OpenPremaster;
  EXPECT_FALSE(is_protected_source(c));
  c.lossy = true;
  EXPECT_TRUE(is_protected_source(c));
  c.lossy = false;
  c.state = SourceState::MasteredLimited;
  EXPECT_TRUE(is_protected_source(c));
  c.state = SourceState::Clipped;
  EXPECT_TRUE(is_protected_source(c));
}

TEST(TrapProtection, AllowanceUsesInputTruePeakHeadroomOnly) {
  const auto p = TrapParameters::make_dev_defaults();
  // Input over the ceiling (KELA-like +2.4 dBTP): no headroom credit.
  EXPECT_DOUBLE_EQ(protected_allowance_lu(2.4, p), p.protected_above_ref_allowance_lu);
  // Input peaking 3 dB below the ceiling: credit = 3 − margin, capped.
  EXPECT_NEAR(protected_allowance_lu(-4.0, p),
              p.protected_above_ref_allowance_lu +
                  std::min(3.0 - p.protected_headroom_margin_db, p.mastered_max_extra_db),
              1e-12);
}

namespace {

struct ProtCase {
  TrapMetrics in, out;
  TrapClassification cls;
  TrapDecision dec;
  ProtectedReference ref;
  TrapDelta delta;
  TrapRenderTelemetry tel;
};

ProtCase mastered_case() {
  const auto p = TrapParameters::make_dev_defaults();
  ProtCase k;
  k.in = open_metrics();
  k.in.lufs_i = -8.8, k.in.plr_db = 11.2, k.in.near_peak_frame_ratio = 0.33;
  k.in.true_peak_dbtp = 2.4, k.in.st_max_lufs = -6.8, k.in.psr_db = 9.2;
  k.cls = classify_trap_source(k.in, p);
  EXPECT_TRUE(TrapAdaptiveEngine{}.decide(k.in, k.cls, p, k.dec));
  k.ref.valid = true;
  k.ref.lufs = -9.8, k.ref.crest_db = 10.1, k.ref.psr_db = 7.0, k.ref.crest400_p10_db = 7.0;
  k.ref.kick_loss_db = 0.4, k.ref.snap_loss_db = 0.5;
  k.ref.limiter_avg_gr_db = 0.6, k.ref.limiter_p95_gr_db = 1.9;
  k.ref.allowance_lu = protected_allowance_lu(2.4, p);
  // A healthy protected output: close to the reference everywhere.
  k.out = k.in;
  k.out.lufs_i = -9.7, k.out.true_peak_dbtp = -1.05, k.out.crest_db = 10.0, k.out.psr_db = 6.9;
  k.out.crest400_p10_db = 6.9;
  k.delta.lufs_change = k.out.lufs_i - k.in.lufs_i;
  k.delta.kick_rise_loss_db = 0.45, k.delta.kick_pairs = 50;
  k.delta.snap_rise_loss_db = 0.55, k.delta.snap_pairs = 50;
  k.tel.safety.limiter_avg_gr_while_active_db = 0.7;
  k.tel.safety.limiter_p95_gr_while_active_db = 2.2;
  return k;
}

std::vector<std::string> protected_gates(const ProtCase& k) {
  const auto p = TrapParameters::make_dev_defaults();
  std::vector<std::string> g;
  for (const auto& f :
       evaluate_trap_gates({k.in, k.out, k.delta, k.tel, k.cls, k.dec, p, &k.ref})) {
    if (f.gate.rfind("protected", 0) == 0) g.push_back(f.gate);
  }
  return g;
}

bool has(const std::vector<std::string>& v, const std::string& s) {
  return std::find(v.begin(), v.end(), s) != v.end();
}

}  // namespace

TEST(TrapProtection, NearReferenceOutputPassesDespiteLargeInputLoss) {
  const auto k = mastered_case();
  // 0.9 LU quieter than the input (would fail the old fixed 0.5 LU guard) but
  // within tolerance of the limiter-only reference → accepted.
  EXPECT_TRUE(protected_gates(k).empty());
}

TEST(TrapProtection, RemasteringIsBlocked) {
  auto k = mastered_case();
  k.out.lufs_i = -9.0;  // 0.8 LU above the reference, no input headroom
  k.out.crest_db = 9.3;
  k.out.psr_db = 6.3;
  const auto g = protected_gates(k);
  EXPECT_TRUE(has(g, kRemasterGate));
  EXPECT_TRUE(has(g, "protected_crest_loss"));
  EXPECT_TRUE(has(g, "protected_psr_loss"));
}

TEST(TrapProtection, OverProcessedQuieterOutputRaisesGuard) {
  auto k = mastered_case();
  k.out.lufs_i = -10.3;  // 0.5 LU below the reference
  EXPECT_TRUE(has(protected_gates(k), kLoudnessGuardGate));
}

TEST(TrapProtection, TransientAndLimiterDegradationVersusReference) {
  auto k = mastered_case();
  k.delta.snap_rise_loss_db = 1.0;  // ref 0.5 + 0.3 allowed
  k.tel.safety.limiter_avg_gr_while_active_db = 1.3;  // ref 0.6 + 0.5 allowed
  const auto g = protected_gates(k);
  EXPECT_TRUE(has(g, "protected_snap_loss"));
  EXPECT_TRUE(has(g, "protected_limiter_gr"));
}
