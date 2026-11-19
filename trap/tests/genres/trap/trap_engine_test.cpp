// End-to-end Trap mastering on synthetic sources, plus opt-in reference-file
// regression (set STEMY_TRAP_REF_TESTS=1; slow).
#include "stemy/audio/wav_io.h"
#include "stemy/genres/trap/trap_mastering_engine.h"
#include "trap_test_signals.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <gtest/gtest.h>

namespace t = stemy::test::trap;
using namespace stemy::genres::trap;
using stemy::audio::AudioBuffer;

namespace {

stemy::audio::AudioFormat fmt(std::uint32_t sr) {
  stemy::audio::AudioFormat f;
  f.sample_rate = sr;
  f.channel_count = 2;
  return f;
}

TrapParameters fast_params() {
  auto p = TrapParameters::make_dev_defaults();
  p.search_max_candidates = 16;
  return p;
}

TrapMasteringStats master(AudioBuffer& b, std::uint32_t sr, const TrapParameters& p) {
  TrapMasteringStats s;
  const auto st = TrapMasteringEngine{}.process_buffer(b, fmt(sr), p, s);
  EXPECT_TRUE(st) << st.message();
  return s;
}

bool gate_failed(const TrapMasteringStats& s, const std::string& gate) {
  for (const auto& f : s.final_gate_failures) {
    if (f.gate == gate) return true;
  }
  return false;
}

class TrapEngineRate : public ::testing::TestWithParam<std::uint32_t> {};

}  // namespace

TEST_P(TrapEngineRate, OpenPremasterIsLiftedWithinTruePeakCeiling) {
  const std::uint32_t sr = GetParam();
  auto b = t::open_premaster(sr);
  const auto p = fast_params();
  const auto s = master(b, sr, p);
  EXPECT_EQ(s.classification.state, SourceState::OpenPremaster);
  EXPECT_GT(s.final_decision.input_gain_db, 0.0);
  EXPECT_GT(s.output_metrics.lufs_i, s.input_metrics.lufs_i + 3.0);
  EXPECT_LE(s.output_metrics.true_peak_dbtp, p.tp_ceiling_dbtp + 0.01);
  EXPECT_FALSE(s.telemetry.safety.had_clipping);
  EXPECT_FALSE(s.candidates.empty());
  EXPECT_EQ(s.candidates.front().phase, "calibration");
  for (const auto& f : s.final_gate_failures) EXPECT_FALSE(f.hard) << f.gate;
}

TEST_P(TrapEngineRate, ClippedSourceIsNotClippedAgain) {
  const std::uint32_t sr = GetParam();
  auto b = t::clipped_input(sr);
  const auto p = fast_params();
  const auto s = master(b, sr, p);
  EXPECT_EQ(s.classification.state, SourceState::Clipped);
  EXPECT_EQ(s.final_decision.clip_max_level, 0);
  EXPECT_FALSE(s.final_decision.clipper.enabled);
  EXPECT_LE(s.final_decision.input_gain_db, p.clipped_max_extra_db + 1e-9);
  EXPECT_LE(s.output_metrics.true_peak_dbtp, p.tp_ceiling_dbtp + 0.01);
}

TEST_P(TrapEngineRate, MasteredSourceStaysNearLimiterOnlyReference) {
  const std::uint32_t sr = GetParam();
  auto b = t::mastered_input(sr);
  const auto p = fast_params();
  const auto s = master(b, sr, p);
  EXPECT_EQ(s.classification.state, SourceState::MasteredLimited);
  EXPECT_DOUBLE_EQ(s.final_decision.base_gain_db, 0.0);
  EXPECT_LE(s.final_decision.input_gain_db, p.mastered_max_extra_db + 1e-9);
  EXPECT_FALSE(s.final_decision.glue.enabled);
  EXPECT_DOUBLE_EQ(s.final_decision.limiter.release_ms, p.limiter_release_mastered_ms);
  ASSERT_TRUE(s.reference_full.valid);
  const double lufs = s.output_metrics.lufs_i, ref = s.reference_full.lufs;
  // Within [reference − tolerance, reference + allowance], or the failure is reported.
  if (lufs < ref - p.protected_below_ref_tolerance_lu - 1e-6) {
    EXPECT_TRUE(gate_failed(s, kLoudnessGuardGate));
  }
  if (lufs > ref + s.reference_full.allowance_lu + 1e-6) {
    EXPECT_TRUE(gate_failed(s, kRemasterGate));
  }
  EXPECT_LE(s.output_metrics.true_peak_dbtp, p.tp_ceiling_dbtp + 0.01);
}

TEST_P(TrapEngineRate, OpenPremasterHasNoProtectedReference) {
  const std::uint32_t sr = GetParam();
  auto b = t::open_premaster(sr, 8.0);
  const auto s = master(b, sr, fast_params());
  EXPECT_FALSE(s.reference_full.valid);
}

INSTANTIATE_TEST_SUITE_P(Rates, TrapEngineRate, ::testing::Values(44100u, 48000u));

TEST(TrapEngine, DeterministicRender) {
  const auto p = fast_params();
  auto a = t::open_premaster(48000, 8.0);
  auto b = a;
  const auto sa = master(a, 48000, p);
  const auto sb = master(b, 48000, p);
  ASSERT_EQ(a.sample_count(), b.sample_count());
  EXPECT_EQ(std::memcmp(a.data(), b.data(), a.sample_count() * sizeof(float)), 0);
  EXPECT_EQ(sa.candidates.size(), sb.candidates.size());
  EXPECT_EQ(sa.stop_reason, sb.stop_reason);
}

TEST(TrapEngine, DifferentSourcesDoNotConvergeToOneLoudness) {
  const auto p = fast_params();
  auto open = t::open_premaster(48000);
  auto mastered = t::mastered_input(48000);
  const auto so = master(open, 48000, p);
  const auto sm = master(mastered, 48000, p);
  // Adaptive outcome: output loudness follows each source's own limits.
  EXPECT_GT(std::fabs(so.output_metrics.lufs_i - sm.output_metrics.lufs_i), 0.5);
}

TEST(TrapEngine, RejectsInvalidInput) {
  const auto p = fast_params();
  AudioBuffer mono(48000, 1);
  TrapMasteringStats s;
  EXPECT_FALSE(TrapMasteringEngine{}.process_buffer(mono, fmt(48000), p, s));
  AudioBuffer ok = t::open_premaster(48000, 4.0);
  auto bad = p;
  bad.tp_ceiling_dbtp = 3.0;
  EXPECT_FALSE(TrapMasteringEngine{}.process_buffer(ok, fmt(48000), bad, s));
}

// ---------------- Opt-in: real reference material ----------------

namespace {

bool ref_tests_enabled() {
  const char* v = std::getenv("STEMY_TRAP_REF_TESTS");
  return v && std::strcmp(v, "1") == 0;
}

std::filesystem::path repo(const std::string& rel) {
  return std::filesystem::path(STEMY_REPO_ROOT) / rel;
}

TrapMasteringStats master_file(const std::filesystem::path& path) {
  stemy::audio::WavReadResult wav;
  EXPECT_TRUE(stemy::audio::read_wav(path, wav));
  TrapMasteringStats s;
  const auto st = TrapMasteringEngine{}.process_buffer(
      wav.buffer, wav.format, TrapParameters::make_dev_defaults(), s);
  EXPECT_TRUE(st) << st.message();
  return s;
}

}  // namespace

TEST(TrapReference, OpenPremasterDevelopmentCase) {
  const auto path = repo("refs/Trap/Bumpman - Consistant (TrakVybez Pre-Master) b vox up 4424.wav");
  if (!ref_tests_enabled() || !std::filesystem::exists(path)) GTEST_SKIP();
  const auto s = master_file(path);
  EXPECT_EQ(s.classification.state, SourceState::OpenPremaster);
  EXPECT_GT(s.output_metrics.lufs_i, s.input_metrics.lufs_i + 6.0);
  EXPECT_LE(s.output_metrics.true_peak_dbtp, -1.0 + 0.01);
  for (const auto& f : s.final_gate_failures) EXPECT_FALSE(f.hard) << f.gate;
}

TEST(TrapReference, ClippedSourceProtection) {
  const auto path = repo("refs/Trap/Derrty (Imma Dog).wav");
  if (!ref_tests_enabled() || !std::filesystem::exists(path)) GTEST_SKIP();
  const auto s = master_file(path);
  EXPECT_EQ(s.classification.state, SourceState::Clipped);
  // Reduced or bypassed, and no additional clipping actually stacked on top.
  EXPECT_LE(s.final_decision.clip_level,
            TrapParameters::make_dev_defaults().clip_max_level_clipped);
  EXPECT_LT(s.telemetry.clipper.pct_samples_shaped, 1e-3);
  EXPECT_LE(s.output_metrics.true_peak_dbtp, -1.0 + 0.01);
}

TEST(TrapReference, MasteredLossySourceProtection) {
  // MP3 source: decode to WAV and point STEMY_TRAP_KELA_WAV at it.
  const char* kela = std::getenv("STEMY_TRAP_KELA_WAV");
  if (!ref_tests_enabled() || !kela || !std::filesystem::exists(kela)) GTEST_SKIP();
  const auto s = master_file(kela);
  EXPECT_EQ(s.classification.state, SourceState::MasteredLimited);
  EXPECT_TRUE(s.classification.lossy);
  EXPECT_DOUBLE_EQ(s.final_decision.air_gain_db, 0.0);
  EXPECT_LE(s.output_metrics.true_peak_dbtp, -1.0 + 0.01);
}

TEST(TrapReference, OutOfGenreHipHopMaterialStaysSafe) {
  if (!ref_tests_enabled()) GTEST_SKIP();
  const auto dir = repo("refs/Hip-Hop/New Audios");
  if (!std::filesystem::exists(dir)) GTEST_SKIP();
  int n = 0;
  for (const auto& e : std::filesystem::directory_iterator(dir)) {
    if (e.path().extension() != ".wav") continue;
    SCOPED_TRACE(e.path().filename().string());
    const auto s = master_file(e.path());
    EXPECT_LE(s.output_metrics.true_peak_dbtp, -1.0 + 0.01);
    EXPECT_FALSE(s.telemetry.safety.had_clipping);
    for (const auto& f : s.final_gate_failures) EXPECT_FALSE(f.hard) << f.gate;
    ++n;
  }
  EXPECT_GT(n, 0);
}
