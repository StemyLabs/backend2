// Hip-Hop v2 freeze guard: renders a fixed probe through config/hiphop/final_v2.json
// and compares against values captured from the STEMY_HIPHOP_FINAL_HANDOFF_V2 tag
// build (ad4a1a5). Any change to Hip-Hop production behaviour fails this test.
#include "hiphop_v2_freeze_signal.h"
#include "stemy/config/config_loader.h"
#include "stemy/mastering/mastering_engine.h"

#include <cmath>
#include <filesystem>
#include <gtest/gtest.h>

namespace {

struct Golden {
  double scale;
  double gain_db, lufs, tp, sum, sumsq, peak;
  double probe[5][2];
};

// Captured from the v2 tag build (Release, x86-64 GCC). Tolerances absorb libm ULP
// differences across platforms while still catching any behavioural change.
constexpr Golden kGolden[] = {
    {1.0, 2.000000000, -14.168654418, -5.845243008, -1.181977059625e+01, 2.001735586346e+04,
     0.500366032,
     {{7.779174298e-02, 2.486627735e-02},
      {8.530317992e-02, 6.661346555e-02},
      {-1.192624401e-02, 1.066042203e-02},
      {1.301591545e-01, 1.289184839e-01},
      {-1.826689579e-02, -4.531861842e-02}}},
    {2.5, -0.656482538, -9.059046409, -1.399887877, 2.191596323219e+00, 6.605271984095e+04,
     0.851136506,
     {{9.156348556e-02, -4.550888669e-03},
      {1.858795583e-01, 1.375734955e-01},
      {7.398542017e-02, 1.079530716e-01},
      {1.608115584e-01, 1.648072898e-01},
      {-1.179592311e-01, -1.692249179e-01}}},
};

}  // namespace

TEST(HipHopV2Freeze, FinalV2RenderMatchesTagBuild) {
  stemy::genres::hiphop::HipHopParameters p;
  const auto cfg = std::filesystem::path(STEMY_REPO_ROOT) / "config/hiphop/final_v2.json";
  ASSERT_TRUE(stemy::config::load_hiphop_config(cfg, p));
  ASSERT_EQ(p.version, "hiphop-final-v2");
  stemy::audio::AudioFormat fmt;
  fmt.sample_rate = 48000;
  fmt.channel_count = 2;

  for (const auto& g : kGolden) {
    SCOPED_TRACE(g.scale);
    auto buf = stemy::test::make_hiphop_freeze_signal(g.scale);
    stemy::mastering::MasteringStats st;
    ASSERT_TRUE(stemy::mastering::MasteringEngine{}.process_buffer(buf, fmt, p, st));
    double sum = 0.0, sq = 0.0, pk = 0.0;
    for (std::size_t i = 0; i < buf.sample_count(); ++i) {
      const double v = buf.data()[i];
      sum += v;
      sq += v * v;
      pk = std::fmax(pk, std::fabs(v));
    }
    EXPECT_NEAR(st.decision.input_gain.gain_db, g.gain_db, 1e-6);
    EXPECT_NEAR(*st.output_analysis.integrated_loudness_lufs, g.lufs, 1e-4);
    EXPECT_NEAR(*st.output_analysis.true_peak_dbtp, g.tp, 1e-4);
    EXPECT_NEAR(sum, g.sum, 1e-3);
    EXPECT_NEAR(sq, g.sumsq, g.sumsq * 1e-6);
    EXPECT_NEAR(pk, g.peak, 1e-6);
    int k = 0;
    for (auto idx : stemy::test::kFreezeProbeIndices) {
      EXPECT_NEAR(buf.at(idx, 0), g.probe[k][0], 1e-6);
      EXPECT_NEAR(buf.at(idx, 1), g.probe[k][1], 1e-6);
      ++k;
    }
  }
}
