#include "stemy/config/trap_config_loader.h"

#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <string>

namespace stemy::config {
namespace {

using genres::trap::TrapParameters;

struct Fields {
  std::map<std::string, double*> d;
  std::map<std::string, int*> i;
  std::map<std::string, bool*> b;
};

Fields bind(TrapParameters& p) {
  Fields f;
  f.b = {{"subsonic_hpf", &p.enable_subsonic_hpf},
         {"dyn808", &p.enable_808_dynamics},
         {"harmonics808", &p.enable_808_harmonics},
         {"glue", &p.enable_glue},
         {"transient_restore", &p.enable_transient_restore},
         {"vocal_presence", &p.enable_vocal_presence},
         {"air_shelf", &p.enable_air_shelf},
         {"mid_saturation", &p.enable_mid_saturation},
         {"clipper", &p.enable_clipper},
         {"clip_true_peak_aware", &p.clip_true_peak_aware},
         {"clip_tp_lf_hold", &p.clip_tp_lf_hold},
         {"clip_tp_kick_freeze", &p.clip_tp_kick_freeze},
         {"clip_tp_asym_hold", &p.clip_tp_asym_hold},
         {"search_local_transient_aware", &p.search_local_transient_aware},
         {"sub_sustain_duck", &p.enable_sub_sustain_duck},
         {"adaptive_sub_extension", &p.enable_adaptive_sub_extension}};
#define D(name) {#name, &p.name}
  f.d = {D(tp_ceiling_dbtp), D(limiter_ceiling_offset_db), D(limiter_release_ms),
         D(limiter_release_open_ms), D(limiter_release_hot_ms), D(limiter_release_mastered_ms),
         D(limiter_release_clipped_ms), D(limiter_release_other_ms), D(subsonic_min_share),
         D(subsonic_dc_threshold_dbfs), D(clip_tp_window_ms), D(clip_tp_split_hz),
         D(clip_tp_kick_freeze_ms), D(clip_tp_kick_freeze_amount), D(clip_tp_asym_pre_ms),
         D(sub_sustain_duck_db), D(sub_sustain_lo_hz), D(sub_sustain_hi_hz),
         D(sub_sustain_lookahead_ms),
         D(protected_below_ref_tolerance_lu),
         D(protected_above_ref_allowance_lu), D(protected_headroom_margin_db),
         D(protected_max_crest_loss_db), D(protected_max_psr_loss_db),
         D(protected_max_crest400_p10_loss_db), D(protected_max_transient_extra_loss_db),
         D(protected_max_limiter_avg_extra_db), D(protected_max_limiter_p95_extra_db),
         D(limiter_lookahead_ms), D(clipped_min_flat_runs_per_min),
         D(clipped_min_sample_peak_dbfs), D(mastered_min_lufs), D(mastered_max_plr_db),
         D(mastered_min_near_peak_ratio), D(mastered_max_lra_lu), D(hot_min_lufs),
         D(open_min_crest_db), D(open_min_psr_db), D(deep_sub_fraction), D(mid_808_fraction),
         D(sustained_decay_ms), D(rhythmic_decay_ms), D(kick_overlap_high), D(dark_presence_db),
         D(dark_presence_full_db), D(bright_presence_db), D(bright_sibilance_p95),
         D(wide_lf_corr), D(lossy_min_step_db), D(lossy_min_depth_db), D(search_floor_lufs),
         D(search_ceiling_lufs), D(search_step_db), D(search_excerpt_s), D(search_preroll_s),
         D(hot_max_extra_db), D(mastered_max_extra_db), D(clipped_max_extra_db),
         D(other_max_extra_db), D(mastered_max_loudness_loss_lu), D(min_loudness_return_per_db),
         D(clip_drive), D(dyn808_threshold_rel_db), D(dyn808_ratio), D(dyn808_attack_ms),
         D(dyn808_release_per_decay), D(dyn808_release_min_ms), D(dyn808_release_max_ms),
         D(dyn808_max_gr_sustained_db), D(dyn808_max_gr_mixed_db), D(dyn808_max_gr_rhythmic_db),
         D(kick_duck_db), D(harm_body_target_share), D(harm_lowmid_guard_share),
         D(harm_max_amount), D(harm_out_hp_hz), D(harm_out_lp_hz), D(glue_min_lra_lu),
         D(glue_min_psr_db), D(glue_threshold_rel_db), D(glue_ratio), D(glue_max_gr_db),
         D(glue_sidechain_hpf_hz), D(kick_restore_max_db), D(snare_restore_max_db),
         D(transient_loss_tolerance_db), D(kick_strong_rise_lo_db), D(kick_strong_rise_hi_db),
         D(snare_strong_rise_lo_db), D(snare_strong_rise_hi_db), D(restore_step_db),
         D(presence_lift_max_db), D(presence_freq_hz), D(presence_cut_max_db), D(deess_max_db),
         D(air_shelf_max_db), D(air_shelf_freq_hz), D(air_max_share), D(midsat_drive),
         D(midsat_mix), D(midsat_lo_hz), D(midsat_hi_hz), D(midsat_protect_hz), D(scale_open),
         D(scale_hot), D(scale_mastered), D(scale_clipped), D(scale_other),
         D(gate_limiter_max_gr_db), D(gate_limiter_avg_gr_db), D(gate_limiter_p95_gr_db),
         D(gate_limiter_pct_gt_6db), D(gate_psr_floor_db), D(gate_psr_max_drop_protected_db),
         D(gate_crest400_p10_floor_db), D(gate_crest400_p10_max_drop_db),
         D(gate_kick_rise_max_loss_db), D(gate_snap_rise_max_loss_db),
         D(gate_low_crest_max_drop_db), D(gate_low_pumping_max_db),
         D(gate_low_energy_max_loss_db), D(gate_lowmid_max_growth_db),
         D(gate_presence_max_growth_db), D(gate_sibilance_max_growth_db),
         D(gate_vocal_max_loss_db), D(gate_hf_max_excess_db), D(gate_above_cutoff_max_fill_db),
         D(gate_tp_safety_max_correction_db), D(gate_max_channel_balance_change_db),
         D(sub_ext_max_db), D(sub_ext_shelf_hz), D(sub_ext_shelf_q), D(sub_ext_min_low_share),
         D(sub_ext_max_deep_fraction), D(sub_ext_max_sub_share), D(sub_ext_min_low_crest_db),
         D(sub_ext_deep_frac_full), D(sub_ext_kick_overlap_thresh), D(sub_ext_kick_overlap_scale),
         D(sub_ext_hot_cap_db), D(sub_ext_min_amount_db), D(sub_ext_near_peak_open),
         D(sub_ext_near_peak_other)};
  f.i = {D(limiter_true_peak_oversample), D(clipped_min_flat_runs), D(search_max_candidates),
         D(search_max_backoffs_per_step), D(full_verify_max_backoffs), D(clip_max_level_open),
         D(clip_max_level_hot), D(clip_max_level_mastered), D(clip_max_level_clipped),
         D(clip_max_level_other), D(clip_start_level_open), D(clip_oversample)};
#undef D
  return f;
}

}  // namespace

Status load_trap_config(const std::filesystem::path& path,
                        genres::trap::TrapParameters& out) {
  std::ifstream in(path);
  if (!in) return Status::Error("Failed to open Trap config: " + path.string());
  nlohmann::json j;
  try {
    in >> j;
  } catch (const std::exception& e) {
    return Status::Error(std::string("Trap config JSON parse error: ") + e.what());
  }
  TrapParameters p = TrapParameters::make_dev_defaults();
  Fields f = bind(p);
  try {
    if (j.contains("genre_id") && j.at("genre_id").get<std::string>() != "trap") {
      return Status::Error("Trap config: genre_id must be \"trap\"");
    }
    if (j.contains("version")) p.version = j.at("version").get<std::string>();
    if (j.contains("stages")) {
      for (const auto& [k, v] : j.at("stages").items()) {
        auto it = f.b.find(k);
        if (it == f.b.end()) return Status::Error("Trap config: unknown stage '" + k + "'");
        *it->second = v.get<bool>();
      }
    }
    if (j.contains("parameters")) {
      for (const auto& [k, v] : j.at("parameters").items()) {
        if (k == "clip_offsets_db") {
          const auto arr = v.get<std::vector<double>>();
          if (arr.size() != 6) return Status::Error("Trap config: clip_offsets_db needs 6 values");
          for (std::size_t i = 0; i < 6; ++i) p.clip_offsets_db[i] = arr[i];
        } else if (auto di = f.d.find(k); di != f.d.end()) {
          *di->second = v.get<double>();
        } else if (auto ii = f.i.find(k); ii != f.i.end()) {
          *ii->second = v.get<int>();
        } else {
          return Status::Error("Trap config: unknown parameter '" + k + "'");
        }
      }
    }
    for (const auto& [k, v] : j.items()) {
      (void)v;
      if (k != "genre_id" && k != "version" && k != "stages" && k != "parameters" &&
          k != "comment") {
        return Status::Error("Trap config: unknown top-level key '" + k + "'");
      }
    }
  } catch (const std::exception& e) {
    return Status::Error(std::string("Trap config type error: ") + e.what());
  }
  if (auto st = p.validate(); !st) return st;
  out = p;
  return Status::Ok();
}

}  // namespace stemy::config
