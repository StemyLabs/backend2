#include "stemy/analysis/true_peak_measure.h"
#include "stemy/dsp/soft_peak_rounder.h"
#include "stemy/genres/trap/trap_dsp.h"
#include "trap_test_signals.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <gtest/gtest.h>

namespace t = stemy::test::trap;
using namespace stemy::genres::trap;
using stemy::audio::AudioBuffer;

namespace {

bool identical(const AudioBuffer& a, const AudioBuffer& b) {
  return a.sample_count() == b.sample_count() &&
         std::memcmp(a.data(), b.data(), a.sample_count() * sizeof(float)) == 0;
}

AudioBuffer tone(std::uint32_t sr, double hz, double amp, double seconds) {
  AudioBuffer b(static_cast<std::size_t>(seconds * sr), 2);
  for (std::size_t i = 0; i < b.frame_count(); ++i) {
    const float s = static_cast<float>(amp * std::sin(2.0 * t::kPi * hz * i / sr));
    b.at(i, 0) = s;
    b.at(i, 1) = s;
  }
  return b;
}

AudioBuffer add(AudioBuffer a, const AudioBuffer& b) {
  for (std::size_t i = 0; i < a.sample_count(); ++i) a.data()[i] += b.data()[i];
  return a;
}

/// out − in: isolates what a stage added (no leakage from strong input tones).
AudioBuffer residual(const AudioBuffer& out, const AudioBuffer& in) {
  AudioBuffer r = out;
  for (std::size_t i = 0; i < r.sample_count(); ++i) r.data()[i] -= in.data()[i];
  return r;
}

bool all_finite(const AudioBuffer& b) {
  for (std::size_t i = 0; i < b.sample_count(); ++i) {
    if (!std::isfinite(b.data()[i])) return false;
  }
  return true;
}

DynamicBandParams dyn808_params() {
  DynamicBandParams p;
  p.enabled = true;
  p.lo_hz = 20.0;
  p.hi_hz = 75.0;
  p.threshold_dbfs = -30.0;
  p.ratio = 4.0;
  p.attack_ms = 30.0;
  p.release_ms = 200.0;
  p.max_gr_db = 3.0;
  return p;
}

class TrapDspRate : public ::testing::TestWithParam<std::uint32_t> {};

}  // namespace

// ---------------- Transparency (bit-exact) at zero amount / disabled ----------------

TEST_P(TrapDspRate, AllStagesBitExactWhenDisabledOrZero) {
  const std::uint32_t sr = GetParam();
  const auto src = t::open_premaster(sr, 3.0);
  {
    AudioBuffer b = src;
    TrapDynamicBand s;
    ASSERT_TRUE(s.prepare(sr, DynamicBandParams{}));
    ASSERT_TRUE(s.process(b));
    EXPECT_TRUE(identical(b, src));
  }
  {
    AudioBuffer b = src;
    auto p = dyn808_params();
    p.max_gr_db = 0.0;
    TrapDynamicBand s;
    ASSERT_TRUE(s.prepare(sr, p));
    ASSERT_TRUE(s.process(b));
    EXPECT_TRUE(identical(b, src));
  }
  {
    AudioBuffer b = src;
    HarmonicsParams p;
    p.enabled = true;
    p.amount = 0.0;
    TrapHarmonics s;
    ASSERT_TRUE(s.prepare(sr, p));
    ASSERT_TRUE(s.process(b));
    EXPECT_TRUE(identical(b, src));
  }
  {
    AudioBuffer b = src;
    TransientRestoreParams p;
    p.enabled = true;  // restore amounts 0
    TrapTransientRestore s;
    ASSERT_TRUE(s.prepare(sr, p));
    ASSERT_TRUE(s.process(b));
    EXPECT_TRUE(identical(b, src));
  }
  {
    AudioBuffer b = src;
    TrapGlue s;
    ASSERT_TRUE(s.prepare(sr, GlueParams{}));
    ASSERT_TRUE(s.process(b));
    EXPECT_TRUE(identical(b, src));
  }
  {
    AudioBuffer b = src;
    MidSaturationParams p;
    p.enabled = true;
    p.drive = 1.0;
    p.mix = 0.0;
    TrapMidSaturation s;
    ASSERT_TRUE(s.prepare(sr, p));
    ASSERT_TRUE(s.process(b));
    EXPECT_TRUE(identical(b, src));
  }
  {
    AudioBuffer b = src;  // peaks −6 dBFS, ceiling +3 dBFS → never engages
    TrapClipperParams p;
    p.enabled = true;
    p.ceiling_dbfs = 3.0;
    TrapClipper s;
    ASSERT_TRUE(s.prepare(sr, p));
    ASSERT_TRUE(s.process(b));
    EXPECT_TRUE(identical(b, src));
  }
}

// ---------------- Determinism ----------------

TEST_P(TrapDspRate, StagesAreDeterministicAndFinite) {
  const std::uint32_t sr = GetParam();
  const auto src = t::open_premaster(sr, 3.0);
  auto run = [&]() {
    AudioBuffer b = src;
    for (std::size_t i = 0; i < b.sample_count(); ++i) b.data()[i] *= 4.0f;  // hot
    TrapDynamicBand d;
    auto dp = dyn808_params();
    dp.kick_duck_enabled = true;
    dp.kick_duck_db = 1.0;
    EXPECT_TRUE(d.prepare(sr, dp));
    EXPECT_TRUE(d.process(b));
    TrapHarmonics h;
    HarmonicsParams hp;
    hp.enabled = true;
    hp.amount = 0.2;
    EXPECT_TRUE(h.prepare(sr, hp));
    EXPECT_TRUE(h.process(b));
    TrapTransientRestore tr;
    TransientRestoreParams tp;
    tp.enabled = true;
    tp.kick_restore_db = 1.5;
    tp.snare_restore_db = 1.0;
    EXPECT_TRUE(tr.prepare(sr, tp));
    EXPECT_TRUE(tr.process(b));
    TrapMidSaturation ms;
    MidSaturationParams mp;
    mp.enabled = true;
    mp.drive = 1.0;
    mp.mix = 0.2;
    EXPECT_TRUE(ms.prepare(sr, mp));
    EXPECT_TRUE(ms.process(b));
    TrapClipper c;
    TrapClipperParams cp;
    cp.enabled = true;
    cp.ceiling_dbfs = 0.0;
    EXPECT_TRUE(c.prepare(sr, cp));
    EXPECT_TRUE(c.process(b));
    return b;
  };
  const auto a = run();
  const auto b = run();
  EXPECT_TRUE(identical(a, b));
  EXPECT_TRUE(all_finite(a));
}

INSTANTIATE_TEST_SUITE_P(Rates, TrapDspRate, ::testing::Values(44100u, 48000u));

// ---------------- Parameter bounds ----------------

TEST(TrapDsp, RejectsInvalidParameters) {
  {
    TrapDynamicBand s;
    auto p = dyn808_params();
    p.hi_hz = 10.0;  // inverted band
    EXPECT_FALSE(s.prepare(48000, p));
    p = dyn808_params();
    p.ratio = 0.5;
    EXPECT_FALSE(s.prepare(48000, p));
    p = dyn808_params();
    p.max_gr_db = 20.0;
    EXPECT_FALSE(s.prepare(48000, p));
    EXPECT_FALSE(s.prepare(0, dyn808_params()));
  }
  {
    TrapHarmonics s;
    HarmonicsParams p;
    p.enabled = true;
    p.amount = 0.8;
    EXPECT_FALSE(s.prepare(48000, p));
    p.amount = 0.1;
    p.out_lp_hz = 50.0;  // below out_hp
    EXPECT_FALSE(s.prepare(48000, p));
  }
  {
    TrapTransientRestore s;
    TransientRestoreParams p;
    p.enabled = true;
    p.kick_restore_db = -1.0;
    EXPECT_FALSE(s.prepare(48000, p));
  }
  {
    TrapGlue s;
    GlueParams p;
    p.enabled = true;
    p.ratio = 0.5;
    EXPECT_FALSE(s.prepare(48000, p));
  }
  {
    TrapMidSaturation s;
    MidSaturationParams p;
    p.enabled = true;
    p.mix = 2.0;
    EXPECT_FALSE(s.prepare(48000, p));
  }
  {
    TrapClipper s;
    TrapClipperParams p;
    p.enabled = true;
    p.ceiling_dbfs = 20.0;
    EXPECT_FALSE(s.prepare(48000, p));
    p.ceiling_dbfs = 0.0;
    p.oversample_factor = 3;
    EXPECT_FALSE(s.prepare(48000, p));
  }
  {
    AudioBuffer mono(100, 1);
    TrapDynamicBand s;
    ASSERT_TRUE(s.prepare(48000, dyn808_params()));
    EXPECT_FALSE(s.process(mono));
  }
}

// ---------------- 808 dynamics ----------------

TEST(Trap808Dynamics, ControlsSustainPreservesAttackAndLeavesMidsAlone) {
  const std::uint32_t sr = 48000;
  // Sustained 40 Hz 808 burst (starts at 0.5 s) + constant 1 kHz content.
  AudioBuffer src(static_cast<std::size_t>(2.5 * sr), 2);
  for (std::size_t i = 0; i < src.frame_count(); ++i) {
    const double tt = static_cast<double>(i) / sr;
    const double b808 = tt >= 0.5 ? 0.5 * std::sin(2.0 * t::kPi * 40.0 * (tt - 0.5)) : 0.0;
    const double mid = 0.05 * std::sin(2.0 * t::kPi * 1000.0 * tt);
    src.at(i, 0) = src.at(i, 1) = static_cast<float>(b808 + mid);
  }
  AudioBuffer out = src;
  TrapDynamicBand s;
  ASSERT_TRUE(s.prepare(sr, dyn808_params()));
  ASSERT_TRUE(s.process(out));
  EXPECT_NEAR(s.telemetry().max_gr_db, 3.0, 0.05);

  // Sustain (1.5–2.5 s) reduced by ~max GR; first 10 ms of the attack much less.
  const std::size_t on = sr / 2;
  const double sus_in = t::band_rms_db(src, sr, 25, 60, on + sr, on + 2 * sr);
  const double sus_out = t::band_rms_db(out, sr, 25, 60, on + sr, on + 2 * sr);
  const double att_in = t::band_rms_db(src, sr, 25, 60, on, on + sr / 100);
  const double att_out = t::band_rms_db(out, sr, 25, 60, on, on + sr / 100);
  EXPECT_LT(sus_out - sus_in, -2.0);
  EXPECT_GT(att_out - att_in, -1.0);  // attack preserved
  // 1 kHz untouched.
  EXPECT_NEAR(t::band_rms_db(out, sr, 800, 1250), t::band_rms_db(src, sr, 800, 1250), 0.05);
}

TEST(Trap808Dynamics, NoReductionBelowThresholdNoFixedCut) {
  const std::uint32_t sr = 48000;
  const auto src = tone(sr, 45.0, 0.01, 2.0);  // −40 dBFS: below −30 threshold
  AudioBuffer out = src;
  TrapDynamicBand s;
  ASSERT_TRUE(s.prepare(sr, dyn808_params()));
  ASSERT_TRUE(s.process(out));
  EXPECT_LT(s.telemetry().max_gr_db, 1e-9);
  EXPECT_TRUE(identical(out, src));
}

TEST(Trap808Dynamics, KickDuckEngagesOnlyOnKickOnsets) {
  const std::uint32_t sr = 48000;
  const auto b808 = t::make_808(4.0, sr, 55.0, 1.0, 1.0, 0.3);
  const auto kick = t::make_kick(4.0, sr, 1.0, 0.4);
  auto with_kick = t::mix({&b808, &kick}, 0.0f);
  auto p = dyn808_params();
  p.max_gr_db = 0.0;  // isolate the duck
  p.kick_duck_enabled = true;
  p.kick_duck_db = 1.0;
  p.kick_level_gate_dbfs = -22.0;  // between 808 leakage and real kick level
  TrapDynamicBand s;
  ASSERT_TRUE(s.prepare(sr, p));
  ASSERT_TRUE(s.process(with_kick));
  EXPECT_GT(s.telemetry().max_duck_db, 0.5);
  EXPECT_LE(s.telemetry().max_duck_db, 1.0 + 1e-9);

  auto no_kick = t::mix({&b808}, 0.0f);
  ASSERT_TRUE(s.prepare(sr, p));
  ASSERT_TRUE(s.process(no_kick));
  EXPECT_LT(s.telemetry().max_duck_db, 0.35);  // 808 alone barely keys the duck
}

TEST(Trap808Dynamics, AutoMakeupLevelsTheBandWithoutLoweringIt) {
  const std::uint32_t sr = 48000;
  // Alternating loud / quiet sustained 45 Hz sections (808 level swings).
  AudioBuffer src(static_cast<std::size_t>(4.0 * sr), 2);
  for (std::size_t i = 0; i < src.frame_count(); ++i) {
    const double tt = static_cast<double>(i) / sr;
    const double amp = (static_cast<int>(tt) % 2 == 0) ? 0.5 : 0.1;
    src.at(i, 0) = src.at(i, 1) = static_cast<float>(amp * std::sin(2.0 * t::kPi * 45.0 * tt));
  }
  auto p = dyn808_params();
  p.threshold_dbfs = -20.0;
  p.auto_makeup = true;
  AudioBuffer out = src;
  TrapDynamicBand s;
  ASSERT_TRUE(s.prepare(sr, p));
  ASSERT_TRUE(s.process(out));
  EXPECT_GT(s.telemetry().makeup_db, 0.5);
  // Overall band energy preserved (±0.5 dB) …
  EXPECT_NEAR(t::band_rms_db(out, sr, 30, 60), t::band_rms_db(src, sr, 30, 60), 0.5);
  // … while the loud/quiet swing is reduced.
  const double swing_in = t::band_rms_db(src, sr, 30, 60, sr / 2, sr) -
                          t::band_rms_db(src, sr, 30, 60, 3 * sr / 2, 2 * sr);
  const double swing_out = t::band_rms_db(out, sr, 30, 60, sr / 2, sr) -
                           t::band_rms_db(out, sr, 30, 60, 3 * sr / 2, 2 * sr);
  EXPECT_LT(swing_out, swing_in - 1.5);
}

// ---------------- 808 harmonics ----------------

TEST(Trap808Harmonics, AddsBodyWithoutAddingSub) {
  const std::uint32_t sr = 48000;
  const auto src = tone(sr, 50.0, 0.4, 3.0);
  AudioBuffer out = src;
  HarmonicsParams p;
  p.enabled = true;
  p.src_lo_hz = 20.0;
  p.src_hi_hz = 75.0;
  p.amount = 0.2;
  TrapHarmonics s;
  ASSERT_TRUE(s.prepare(sr, p));
  ASSERT_TRUE(s.process(out));
  const std::size_t st = sr / 2;
  const auto added = residual(out, src);
  const double fund = t::band_rms_db(src, sr, 45, 55, st);
  // Harmonics land in the 120–250 Hz body region (3rd/4th/5th of 50 Hz) …
  EXPECT_GT(t::band_rms_db(added, sr, 140, 160, st), fund - 30.0);
  EXPECT_GT(t::band_rms_db(added, sr, 190, 210, st), fund - 35.0);
  // … nothing is added at the fundamental (no sub boost) or far above the body band.
  EXPECT_LT(t::band_rms_db(added, sr, 45, 55, st), fund - 30.0);  // < 0.3 dB change
  EXPECT_LT(t::band_rms_db(added, sr, 800, 4000, st), fund - 50.0);
}

// ---------------- Transient restore ----------------

TEST(TrapTransientRestore, BoostsOnsetsNotSteadyState) {
  const std::uint32_t sr = 48000;
  const auto snare = t::make_snare(4.0, sr, 0.5, 0.8, 0.25);
  AudioBuffer src = t::mix({&snare}, 0.0f);
  AudioBuffer out = src;
  TransientRestoreParams p;
  p.enabled = true;
  p.snare_restore_db = 2.0;
  TrapTransientRestore s;
  ASSERT_TRUE(s.prepare(sr, p));
  ASSERT_TRUE(s.process(out));
  EXPECT_GT(s.max_snare_boost_db(), 1.0);
  EXPECT_DOUBLE_EQ(s.max_kick_boost_db(), 0.0);

  const auto steady = tone(sr, 3000.0, 0.3, 3.0);
  AudioBuffer so = steady;
  ASSERT_TRUE(s.prepare(sr, p));
  ASSERT_TRUE(s.process(so));
  const std::size_t st = sr;  // after start-up
  EXPECT_NEAR(t::band_rms_db(so, sr, 2000, 4000, st), t::band_rms_db(steady, sr, 2000, 4000, st),
              0.1);
}

// ---------------- Glue ----------------

TEST(TrapGlue, SidechainHpfIgnores808) {
  const std::uint32_t sr = 48000;
  GlueParams p;
  p.enabled = true;
  p.threshold_dbfs = -30.0;
  p.ratio = 2.0;
  p.max_gr_db = 3.0;
  TrapGlue s;
  AudioBuffer low = tone(sr, 40.0, 0.5, 2.0);
  ASSERT_TRUE(s.prepare(sr, p));
  ASSERT_TRUE(s.process(low));
  EXPECT_LT(s.telemetry().max_gr_db, 0.5);
  AudioBuffer mid = tone(sr, 1000.0, 0.5, 2.0);
  ASSERT_TRUE(s.prepare(sr, p));
  ASSERT_TRUE(s.process(mid));
  EXPECT_NEAR(s.telemetry().max_gr_db, 3.0, 0.05);
}

// ---------------- Mid saturation ----------------

TEST(TrapMidSaturation, ProtectsTrebleAndLeavesSubAlone) {
  const std::uint32_t sr = 44100;
  const auto src = add(tone(sr, 40.0, 0.3, 2.0), tone(sr, 1500.0, 0.3, 2.0));
  AudioBuffer out = src;
  MidSaturationParams p;
  p.enabled = true;
  p.drive = 3.0;
  p.mix = 0.5;
  p.protect_hz = 6000.0;
  TrapMidSaturation s;
  ASSERT_TRUE(s.prepare(sr, p));
  ASSERT_TRUE(s.process(out));
  const std::size_t st = sr / 2;
  const auto added = residual(out, src);
  // Harmonics of 1.5 kHz are added below the protect frequency …
  const double h3 = t::band_rms_db(added, sr, 4200, 4800, st);
  EXPECT_GT(h3, -70.0);
  // … strongly attenuated above it, and the 40 Hz sub is not touched.
  EXPECT_LT(t::band_rms_db(added, sr, 11000, 16000, st), h3 - 20.0);
  EXPECT_LT(t::band_rms_db(added, sr, 30, 50, st), t::band_rms_db(src, sr, 30, 50, st) - 60.0);
}

// ---------------- Clipper ----------------

TEST(TrapClipper, ShapesPeaksAndLeavesUnclippedSamplesBitExact) {
  const std::uint32_t sr = 48000;
  // Quiet tone with one loud transient region.
  AudioBuffer src = tone(sr, 1000.0, 0.2, 1.0);
  // Smooth (Hann-windowed) loud 200 Hz burst added on top.
  const std::size_t b0 = sr / 2, blen = sr / 50;
  for (std::size_t k = 0; k < blen; ++k) {
    const double w = 0.5 * (1.0 - std::cos(2.0 * t::kPi * k / (blen - 1)));
    const float v = static_cast<float>(1.6 * w * std::sin(2.0 * t::kPi * 200.0 * k / sr));
    src.at(b0 + k, 0) += v;
    src.at(b0 + k, 1) += v;
  }
  TrapClipperParams p;
  p.enabled = true;
  p.ceiling_dbfs = 0.0;
  p.drive = 2.0;
  p.oversample_factor = 4;
  AudioBuffer out = src;
  TrapClipper c;
  ASSERT_TRUE(c.prepare(sr, p));
  ASSERT_TRUE(c.process(out));
  EXPECT_LT(c.telemetry().peak_after_dbfs, c.telemetry().peak_before_dbfs - 2.0);
  EXPECT_GT(c.telemetry().pct_samples_shaped, 0.0);
  // Far from the burst the Trap clipper is bit-exact …
  for (std::size_t i = 0; i < sr / 4; ++i) ASSERT_EQ(out.at(i, 0), src.at(i, 0));

  // … whereas the shared SoftPeakRounder's oversampling filter touches every sample.
  stemy::dsp::SoftPeakRoundParams sp;
  sp.enabled = true;
  sp.ceiling_dbfs = 0.0;
  sp.drive = 2.0;
  sp.oversample_factor = 4;
  stemy::dsp::SoftPeakRounder raw;
  ASSERT_TRUE(raw.prepare(sp));
  AudioBuffer raw_out = src;
  ASSERT_TRUE(raw.process(raw_out));
  double max_diff = 0.0;
  for (std::size_t i = 0; i < sr / 4; ++i) {
    max_diff = std::max(max_diff, static_cast<double>(std::fabs(raw_out.at(i, 0) - src.at(i, 0))));
  }
  EXPECT_GT(max_diff, 1e-3);
}

// ---------------- True-peak-aware clipper (Phase 3B) ----------------

namespace {

/// Quarter-Nyquist sine at 45° phase: sample peaks are 0.707·A but the true
/// (reconstructed) peak is A — worst case for sample-domain clipping.
AudioBuffer isp_heavy(std::uint32_t sr, double amp, double seconds) {
  AudioBuffer b(static_cast<std::size_t>(seconds * sr), 2);
  for (std::size_t i = 0; i < b.frame_count(); ++i) {
    const float v = static_cast<float>(amp * std::sin(t::kPi / 2.0 * i + t::kPi / 4.0));
    b.at(i, 0) = b.at(i, 1) = v;
  }
  return b;
}

}  // namespace

TEST(TrapClipperTruePeak, ReconstructionMatchesSharedTruePeakMeter) {
  const auto b = t::open_premaster(48000, 4.0);
  const auto pk = reconstructed_peaks(b);
  const double mine = 20.0 * std::log10(*std::max_element(pk.begin(), pk.end()));
  const double shared = 20.0 * std::log10(stemy::analysis::measure_true_peak_linear(b, 4));
  EXPECT_NEAR(mine, shared, 0.15);
}

TEST_P(TrapDspRate, TruePeakAwareClipperHoldsReconstructedPeakAtCeiling) {
  const std::uint32_t sr = GetParam();
  const auto src = add(isp_heavy(sr, 1.4, 1.0), tone(sr, 100.0, 0.3, 1.0));
  TrapClipperParams p;
  p.enabled = true;
  p.ceiling_dbfs = -1.0;
  p.drive = 2.0;
  p.oversample_factor = 4;

  AudioBuffer plain = src;  // sample-domain clipper only
  TrapClipper c1;
  ASSERT_TRUE(c1.prepare(sr, p));
  ASSERT_TRUE(c1.process(plain));
  const double tp_plain = 20.0 * std::log10(stemy::analysis::measure_true_peak_linear(plain, 4));
  EXPECT_GT(tp_plain, -1.0 + 0.5);  // overshoot + inter-sample peaks: the Phase 3A issue

  p.true_peak_aware = true;
  AudioBuffer tpa = src;
  TrapClipper c2;
  ASSERT_TRUE(c2.prepare(sr, p));
  ASSERT_TRUE(c2.process(tpa));
  const double tp_tpa = 20.0 * std::log10(stemy::analysis::measure_true_peak_linear(tpa, 4));
  EXPECT_LE(tp_tpa, -1.0 + 0.1);
  EXPECT_GT(c2.telemetry().pct_samples_tp_shaped, 0.0);
  EXPECT_LE(c2.telemetry().tp_after_dbtp, -1.0 + 0.05);

  AudioBuffer again = src;  // deterministic
  TrapClipper c3;
  ASSERT_TRUE(c3.prepare(sr, p));
  ASSERT_TRUE(c3.process(again));
  EXPECT_TRUE(identical(again, tpa));
}

TEST(TrapClipperTruePeak, BitExactWhenTruePeakBelowCeiling) {
  const std::uint32_t sr = 48000;
  const auto src = t::open_premaster(sr, 3.0);  // TP well below +3 dBFS
  TrapClipperParams p;
  p.enabled = true;
  p.ceiling_dbfs = 3.0;
  p.true_peak_aware = true;
  AudioBuffer b = src;
  TrapClipper c;
  ASSERT_TRUE(c.prepare(sr, p));
  ASSERT_TRUE(c.process(b));
  EXPECT_TRUE(identical(b, src));
  EXPECT_DOUBLE_EQ(c.telemetry().pct_samples_tp_shaped, 0.0);
}

TEST(TrapClipperTruePeak, ShapingIsLocalNotABroadGainChange) {
  const std::uint32_t sr = 48000;
  // Quiet tone with a single loud ISP-heavy burst: only the burst region moves.
  AudioBuffer src = tone(sr, 1000.0, 0.2, 1.0);
  const auto burst = isp_heavy(sr, 1.5, 0.01);
  for (std::size_t i = 0; i < burst.frame_count(); ++i) {
    src.at(sr / 2 + i, 0) += burst.at(i, 0);
    src.at(sr / 2 + i, 1) += burst.at(i, 1);
  }
  TrapClipperParams p;
  p.enabled = true;
  p.ceiling_dbfs = 0.0;
  p.true_peak_aware = true;
  AudioBuffer out = src;
  TrapClipper c;
  ASSERT_TRUE(c.prepare(sr, p));
  ASSERT_TRUE(c.process(out));
  EXPECT_LT(c.telemetry().pct_samples_tp_shaped, 3.0);
  for (std::size_t i = 0; i < sr / 4; ++i) ASSERT_EQ(out.at(i, 0), src.at(i, 0));
}

TEST(TrapClipperTruePeak, RejectsInvalidWindow) {
  TrapClipperParams p;
  p.enabled = true;
  p.ceiling_dbfs = 0.0;
  p.true_peak_aware = true;
  p.tp_window_ms = 0.0;
  TrapClipper c;
  EXPECT_FALSE(c.prepare(48000, p));
  p.tp_window_ms = 0.35;
  EXPECT_FALSE(c.prepare(0, p));
  EXPECT_TRUE(c.prepare(48000, p));
}

TEST(TrapClipperTruePeak, AsymHoldStillCapsTruePeak) {
  // Phase 3D experimental path: asymmetric hold must still meet the ceiling.
  const std::uint32_t sr = 48000;
  const auto src = isp_heavy(sr, 1.8, 0.05);
  TrapClipperParams p;
  p.enabled = true;
  p.ceiling_dbfs = -1.0;
  p.drive = 2.0;
  p.oversample_factor = 4;
  p.true_peak_aware = true;
  p.tp_asym_hold = true;
  p.tp_asym_pre_ms = 0.05;
  AudioBuffer out = src;
  TrapClipper c;
  ASSERT_TRUE(c.prepare(sr, p));
  ASSERT_TRUE(c.process(out));
  EXPECT_LE(c.telemetry().tp_after_dbtp, -1.0 + 0.05);
  EXPECT_GT(c.telemetry().pct_samples_tp_shaped, 0.0);

  p.tp_asym_pre_ms = 1.0;  // > window_window_ms
  EXPECT_FALSE(c.prepare(sr, p));
}

TEST(TrapSubSustainDuck, DisabledIsBitExact) {
  const std::uint32_t sr = 48000;
  auto src = add(tone(sr, 40.0, 0.4, 0.5), tone(sr, 90.0, 0.3, 0.5));
  SubSustainDuckParams p;
  p.enabled = false;
  AudioBuffer out = src;
  TrapSubSustainDuck d;
  ASSERT_TRUE(d.prepare(sr, p));
  ASSERT_TRUE(d.process(out));
  EXPECT_TRUE(identical(out, src));
}

TEST(TrapSubSustainDuck, EngagesOnKickBandBurst) {
  const std::uint32_t sr = 48000;
  AudioBuffer src = tone(sr, 40.0, 0.5, 0.4);
  const auto kick = tone(sr, 90.0, 0.8, 0.02);
  const std::size_t at = static_cast<std::size_t>(0.2 * sr);
  for (std::size_t i = 0; i < kick.frame_count(); ++i) {
    src.at(at + i, 0) += kick.at(i, 0);
    src.at(at + i, 1) += kick.at(i, 1);
  }
  SubSustainDuckParams p;
  p.enabled = true;
  p.duck_db = 4.0;
  p.lo_hz = 25.0;
  p.hi_hz = 55.0;
  p.lookahead_ms = 4.0;
  p.kick_level_gate_dbfs = -60.0;
  AudioBuffer out = src;
  TrapSubSustainDuck d;
  ASSERT_TRUE(d.prepare(sr, p));
  ASSERT_TRUE(d.process(out));
  EXPECT_GT(d.telemetry().max_duck_db, 0.5);
  EXPECT_FALSE(identical(out, src));
}
