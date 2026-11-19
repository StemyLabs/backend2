#include "stemy/config/trap_config_loader.h"
#include "stemy/genres/trap/trap_parameters.h"

#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>

using stemy::genres::trap::TrapParameters;

namespace {

std::filesystem::path write_temp(const std::string& name, const std::string& body) {
  const auto path = std::filesystem::temp_directory_path() / ("stemy_trap_" + name + ".json");
  std::ofstream(path) << body;
  return path;
}

}  // namespace

TEST(TrapParameters, DevDefaultsValidate) {
  EXPECT_TRUE(TrapParameters::make_dev_defaults().validate());
  EXPECT_EQ(TrapParameters::make_dev_defaults().genre_id, "trap");
}

TEST(TrapParameters, RejectsOutOfRangeValues) {
  {
    auto p = TrapParameters::make_dev_defaults();
    p.tp_ceiling_dbtp = 0.5;  // above 0 dBTP
    EXPECT_FALSE(p.validate());
  }
  {
    auto p = TrapParameters::make_dev_defaults();
    p.limiter_ceiling_offset_db = 0.5;  // exceeds the shared limiter's ISP margin
    EXPECT_FALSE(p.validate());
  }
  {
    auto p = TrapParameters::make_dev_defaults();
    p.search_ceiling_lufs = -12.0;  // below floor
    EXPECT_FALSE(p.validate());
  }
  {
    auto p = TrapParameters::make_dev_defaults();
    p.clip_offsets_db[2] = 5.0;  // ladder must decrease
    EXPECT_FALSE(p.validate());
  }
  {
    auto p = TrapParameters::make_dev_defaults();
    p.clip_max_level_open = 7;
    EXPECT_FALSE(p.validate());
  }
  {
    auto p = TrapParameters::make_dev_defaults();
    p.harm_max_amount = 0.9;
    EXPECT_FALSE(p.validate());
  }
  {
    auto p = TrapParameters::make_dev_defaults();
    p.dyn808_release_min_ms = 600.0;  // above max
    EXPECT_FALSE(p.validate());
  }
  {
    auto p = TrapParameters::make_dev_defaults();
    p.clip_oversample = 3;
    EXPECT_FALSE(p.validate());
  }
}

TEST(TrapConfig, LoadsDevelopmentConfig) {
  TrapParameters p;
  const auto path = std::filesystem::path(STEMY_REPO_ROOT) / "config/trap/dev_phase2.json";
  ASSERT_TRUE(stemy::config::load_trap_config(path, p));
  EXPECT_EQ(p.version, "trap-dev-p2");
  EXPECT_DOUBLE_EQ(p.tp_ceiling_dbtp, -1.0);
}

TEST(TrapConfig, LoadsAdaptiveSubExtensionStage) {
  const auto path = write_temp("sub_ext", R"({"genre_id":"trap","version":"t",
    "stages":{"adaptive_sub_extension":true},
    "parameters":{"sub_ext_max_db":0.8}})");
  TrapParameters p;
  ASSERT_TRUE(stemy::config::load_trap_config(path, p));
  EXPECT_TRUE(p.enable_adaptive_sub_extension);
  EXPECT_DOUBLE_EQ(p.sub_ext_max_db, 0.8);
}

TEST(TrapConfig, OverridesStagesAndParameters) {
  const auto path = write_temp("override", R"({"genre_id":"trap","version":"t",
    "stages":{"clipper":false},
    "parameters":{"search_step_db":0.25,"search_max_candidates":10,
                  "clip_offsets_db":[5,4,3,2,1,0.25]}})");
  TrapParameters p;
  ASSERT_TRUE(stemy::config::load_trap_config(path, p));
  EXPECT_FALSE(p.enable_clipper);
  EXPECT_DOUBLE_EQ(p.search_step_db, 0.25);
  EXPECT_EQ(p.search_max_candidates, 10);
  EXPECT_DOUBLE_EQ(p.clip_offsets_db[5], 0.25);
}

TEST(TrapConfig, RejectsUnknownKeysAndWrongGenre) {
  TrapParameters p;
  EXPECT_FALSE(stemy::config::load_trap_config(
      write_temp("unknown_param", R"({"parameters":{"not_a_param":1}})"), p));
  EXPECT_FALSE(stemy::config::load_trap_config(
      write_temp("unknown_stage", R"({"stages":{"widener":true}})"), p));
  EXPECT_FALSE(stemy::config::load_trap_config(
      write_temp("unknown_top", R"({"provisional":{}})"), p));
  EXPECT_FALSE(stemy::config::load_trap_config(
      write_temp("genre", R"({"genre_id":"hiphop"})"), p));
  EXPECT_FALSE(stemy::config::load_trap_config(
      write_temp("range", R"({"parameters":{"tp_ceiling_dbtp":1.0}})"), p));
}

TEST(TrapConfig, HipHopConfigIsNotAcceptedAsTrap) {
  TrapParameters p;
  const auto path = std::filesystem::path(STEMY_REPO_ROOT) / "config/hiphop/final_v2.json";
  EXPECT_FALSE(stemy::config::load_trap_config(path, p));
}
