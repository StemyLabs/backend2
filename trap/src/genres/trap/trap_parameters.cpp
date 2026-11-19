#include "stemy/genres/trap/trap_parameters.h"

#include <cmath>
#include <string>

namespace stemy::genres::trap {
namespace {

bool in_range(double v, double lo, double hi) {
  return std::isfinite(v) && v >= lo && v <= hi;
}

}  // namespace

Status TrapParameters::validate() const {
  struct Check {
    const char* name;
    double value;
    double lo;
    double hi;
  };
  const Check checks[] = {
      {"tp_ceiling_dbtp", tp_ceiling_dbtp, -6.0, -0.1},
      {"limiter_ceiling_offset_db", limiter_ceiling_offset_db, 0.0, 0.35},
      {"limiter_release_ms", limiter_release_ms, 5.0, 1000.0},
      {"limiter_lookahead_ms", limiter_lookahead_ms, 0.1, 10.0},
      {"subsonic_min_share", subsonic_min_share, 0.0, 1.0},
      {"subsonic_dc_threshold_dbfs", subsonic_dc_threshold_dbfs, -120.0, -20.0},
      {"clip_tp_window_ms", clip_tp_window_ms, 0.05, 5.0},
      {"clip_tp_split_hz", clip_tp_split_hz, 80.0, 800.0},
      {"clip_tp_kick_freeze_ms", clip_tp_kick_freeze_ms, 4.0, 40.0},
      {"clip_tp_kick_freeze_amount", clip_tp_kick_freeze_amount, 0.0, 1.0},
      {"clip_tp_asym_pre_ms", clip_tp_asym_pre_ms, 0.0, 5.0},
      {"protected_below_ref_tolerance_lu", protected_below_ref_tolerance_lu, 0.0, 3.0},
      {"protected_above_ref_allowance_lu", protected_above_ref_allowance_lu, 0.0, 3.0},
      {"protected_headroom_margin_db", protected_headroom_margin_db, 0.0, 6.0},
      {"protected_max_crest_loss_db", protected_max_crest_loss_db, 0.0, 6.0},
      {"protected_max_psr_loss_db", protected_max_psr_loss_db, 0.0, 6.0},
      {"protected_max_crest400_p10_loss_db", protected_max_crest400_p10_loss_db, 0.0, 6.0},
      {"protected_max_transient_extra_loss_db", protected_max_transient_extra_loss_db, 0.0, 6.0},
      {"protected_max_limiter_avg_extra_db", protected_max_limiter_avg_extra_db, 0.0, 6.0},
      {"protected_max_limiter_p95_extra_db", protected_max_limiter_p95_extra_db, 0.0, 12.0},
      {"search_floor_lufs", search_floor_lufs, -24.0, -3.0},
      {"search_ceiling_lufs", search_ceiling_lufs, -24.0, -3.0},
      {"search_step_db", search_step_db, 0.1, 2.0},
      {"search_excerpt_s", search_excerpt_s, 0.0, 600.0},
      {"search_preroll_s", search_preroll_s, 0.0, 10.0},
      {"hot_max_extra_db", hot_max_extra_db, 0.0, 12.0},
      {"mastered_max_extra_db", mastered_max_extra_db, 0.0, 6.0},
      {"clipped_max_extra_db", clipped_max_extra_db, 0.0, 6.0},
      {"other_max_extra_db", other_max_extra_db, 0.0, 12.0},
      {"mastered_max_loudness_loss_lu", mastered_max_loudness_loss_lu, 0.0, 3.0},
      {"min_loudness_return_per_db", min_loudness_return_per_db, 0.0, 1.0},
      {"clip_drive", clip_drive, 0.1, 8.0},
      {"dyn808_threshold_rel_db", dyn808_threshold_rel_db, -24.0, 12.0},
      {"dyn808_ratio", dyn808_ratio, 1.0, 10.0},
      {"dyn808_attack_ms", dyn808_attack_ms, 1.0, 200.0},
      {"dyn808_release_per_decay", dyn808_release_per_decay, 0.1, 4.0},
      {"dyn808_release_min_ms", dyn808_release_min_ms, 10.0, 2000.0},
      {"dyn808_release_max_ms", dyn808_release_max_ms, 10.0, 2000.0},
      {"dyn808_max_gr_sustained_db", dyn808_max_gr_sustained_db, 0.0, 6.0},
      {"dyn808_max_gr_mixed_db", dyn808_max_gr_mixed_db, 0.0, 6.0},
      {"dyn808_max_gr_rhythmic_db", dyn808_max_gr_rhythmic_db, 0.0, 6.0},
      {"kick_duck_db", kick_duck_db, 0.0, 3.0},
      {"sub_sustain_duck_db", sub_sustain_duck_db, 0.0, 8.0},
      {"sub_sustain_lo_hz", sub_sustain_lo_hz, 15.0, 80.0},
      {"sub_sustain_hi_hz", sub_sustain_hi_hz, 30.0, 120.0},
      {"sub_sustain_lookahead_ms", sub_sustain_lookahead_ms, 0.0, 20.0},
      {"harm_body_target_share", harm_body_target_share, 0.0, 0.5},
      {"harm_lowmid_guard_share", harm_lowmid_guard_share, 0.0, 0.5},
      {"harm_max_amount", harm_max_amount, 0.0, 0.5},
      {"harm_out_hp_hz", harm_out_hp_hz, 40.0, 400.0},
      {"harm_out_lp_hz", harm_out_lp_hz, 100.0, 1000.0},
      {"glue_ratio", glue_ratio, 1.0, 4.0},
      {"glue_max_gr_db", glue_max_gr_db, 0.0, 6.0},
      {"glue_sidechain_hpf_hz", glue_sidechain_hpf_hz, 20.0, 300.0},
      {"kick_restore_max_db", kick_restore_max_db, 0.0, 4.0},
      {"snare_restore_max_db", snare_restore_max_db, 0.0, 3.0},
      {"restore_step_db", restore_step_db, 0.1, 2.0},
      {"presence_lift_max_db", presence_lift_max_db, 0.0, 3.0},
      {"presence_cut_max_db", presence_cut_max_db, 0.0, 6.0},
      {"deess_max_db", deess_max_db, 0.0, 8.0},
      {"air_shelf_max_db", air_shelf_max_db, 0.0, 2.0},
      {"midsat_drive", midsat_drive, 0.0, 4.0},
      {"midsat_mix", midsat_mix, 0.0, 0.5},
      {"midsat_lo_hz", midsat_lo_hz, 40.0, 1000.0},
      {"midsat_hi_hz", midsat_hi_hz, 1000.0, 12000.0},
      {"midsat_protect_hz", midsat_protect_hz, 2000.0, 16000.0},
      {"scale_open", scale_open, 0.0, 1.5},
      {"scale_hot", scale_hot, 0.0, 1.5},
      {"scale_mastered", scale_mastered, 0.0, 1.5},
      {"scale_clipped", scale_clipped, 0.0, 1.5},
      {"scale_other", scale_other, 0.0, 1.5},
      {"sub_ext_max_db", sub_ext_max_db, 0.0, 1.0},
      {"sub_ext_shelf_hz", sub_ext_shelf_hz, 20.0, 120.0},
      {"sub_ext_shelf_q", sub_ext_shelf_q, 0.1, 2.0},
      {"sub_ext_min_low_share", sub_ext_min_low_share, 0.0, 1.0},
      {"sub_ext_max_deep_fraction", sub_ext_max_deep_fraction, 0.0, 1.0},
      {"sub_ext_max_sub_share", sub_ext_max_sub_share, 0.0, 1.0},
      {"sub_ext_min_low_crest_db", sub_ext_min_low_crest_db, 0.0, 40.0},
      {"sub_ext_deep_frac_full", sub_ext_deep_frac_full, 0.0, 1.0},
      {"sub_ext_kick_overlap_thresh", sub_ext_kick_overlap_thresh, 0.0, 1.0},
      {"sub_ext_kick_overlap_scale", sub_ext_kick_overlap_scale, 0.0, 1.0},
      {"sub_ext_hot_cap_db", sub_ext_hot_cap_db, 0.0, 1.0},
      {"sub_ext_min_amount_db", sub_ext_min_amount_db, 0.0, 1.0},
      {"sub_ext_near_peak_open", sub_ext_near_peak_open, 0.0, 1.0},
      {"sub_ext_near_peak_other", sub_ext_near_peak_other, 0.0, 1.0},
  };
  for (const auto& c : checks) {
    if (!in_range(c.value, c.lo, c.hi)) {
      return Status::Error(std::string("TrapParameters: ") + c.name + " out of range");
    }
  }
  for (double r : {limiter_release_open_ms, limiter_release_hot_ms, limiter_release_mastered_ms,
                   limiter_release_clipped_ms, limiter_release_other_ms}) {
    if (!(r == 0.0 || in_range(r, 5.0, 1000.0))) {
      return Status::Error("TrapParameters: per-state limiter release must be 0 or 5..1000 ms");
    }
  }
  if (search_ceiling_lufs < search_floor_lufs) {
    return Status::Error("TrapParameters: search_ceiling_lufs below search_floor_lufs");
  }
  if (dyn808_release_max_ms < dyn808_release_min_ms) {
    return Status::Error("TrapParameters: dyn808 release max below min");
  }
  if (harm_out_lp_hz <= harm_out_hp_hz || midsat_hi_hz <= midsat_lo_hz ||
      sub_sustain_hi_hz <= sub_sustain_lo_hz) {
    return Status::Error("TrapParameters: band edges inverted");
  }
  if (sub_ext_deep_frac_full >= sub_ext_max_deep_fraction) {
    return Status::Error("TrapParameters: sub_ext_deep_frac_full must be < sub_ext_max_deep_fraction");
  }
  if (sub_ext_hot_cap_db > sub_ext_max_db) {
    return Status::Error("TrapParameters: sub_ext_hot_cap_db above sub_ext_max_db");
  }
  if (clipped_min_flat_runs < 1) {
    return Status::Error("TrapParameters: clipped_min_flat_runs must be >= 1");
  }
  if (search_max_candidates < 1 || search_max_candidates > 200 ||
      search_max_backoffs_per_step < 0 || search_max_backoffs_per_step > 10 ||
      full_verify_max_backoffs < 0 || full_verify_max_backoffs > 10) {
    return Status::Error("TrapParameters: search budget out of range");
  }
  double prev = 1e9;
  for (double o : clip_offsets_db) {
    if (!in_range(o, 0.0, 12.0) || o >= prev) {
      return Status::Error("TrapParameters: clip_offsets_db must be decreasing in [0,12]");
    }
    prev = o;
  }
  const int levels[] = {clip_max_level_open, clip_max_level_hot, clip_max_level_mastered,
                        clip_max_level_clipped, clip_max_level_other, clip_start_level_open};
  for (int l : levels) {
    if (l < 0 || l > 6) {
      return Status::Error("TrapParameters: clip level out of range [0,6]");
    }
  }
  if (clip_oversample != 1 && clip_oversample != 2 && clip_oversample != 4 &&
      clip_oversample != 8) {
    return Status::Error("TrapParameters: clip_oversample must be 1,2,4,8");
  }
  if (limiter_true_peak_oversample != 2 && limiter_true_peak_oversample != 4 &&
      limiter_true_peak_oversample != 8) {
    return Status::Error("TrapParameters: limiter_true_peak_oversample must be 2,4,8");
  }
  return Status::Ok();
}

}  // namespace stemy::genres::trap
