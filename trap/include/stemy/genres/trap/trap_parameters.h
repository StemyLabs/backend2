#pragma once

#include "stemy/core/status.h"

#include <string>

namespace stemy::genres::trap {

/// Trap genre parameters. Independent of Hip-Hop parameters: nothing here is
/// read by the Hip-Hop chain, and no Hip-Hop value is inherited.
///
/// Every threshold is a measurable-property rule. Nothing is keyed to a file.
/// Values are Phase 2 development defaults (not a production operating point).
struct TrapParameters {
  std::string genre_id = "trap";
  std::string version = "trap-dev-p2";

  // ---------------- Stage enables (master switches) ----------------
  /// Master switch; the HPF is additionally adaptive (see subsonic_* below).
  bool enable_subsonic_hpf = true;
  bool enable_808_dynamics = true;
  bool enable_808_harmonics = true;
  bool enable_glue = true;
  bool enable_transient_restore = true;
  bool enable_vocal_presence = true;
  bool enable_air_shelf = true;
  bool enable_mid_saturation = true;
  bool enable_clipper = true;
  /// Phase 5: adaptive 40 Hz low-shelf (Version C ceiling). Default OFF.
  bool enable_adaptive_sub_extension = false;

  // ---------------- True peak / limiter ----------------
  /// Final true-peak ceiling (enforced by TruePeakSafety + hard gate).
  double tp_ceiling_dbtp = -1.0;
  /// The shared ISP-aware limiter controls to (ceiling − 0.35 dB). Raising the
  /// limiter's nominal ceiling by this offset recovers that margin without
  /// touching the shared limiter. TruePeakSafety still enforces tp_ceiling_dbtp.
  double limiter_ceiling_offset_db = 0.30;
  double limiter_release_ms = 80.0;
  /// Source-aware release (experimental, Phase 3B). 0 = use limiter_release_ms,
  /// so behaviour is unchanged until a per-state candidate is promoted.
  double limiter_release_open_ms = 0.0;  // 150 ms remains an experiment (config only)
  double limiter_release_hot_ms = 0.0;
  /// Promoted in Phase 3C (Phase 3B evidence: +0.18 LU KELA, +0.08 LU Derrty,
  /// no metric degradation).
  double limiter_release_mastered_ms = 50.0;
  double limiter_release_clipped_ms = 50.0;
  double limiter_release_other_ms = 0.0;
  double limiter_lookahead_ms = 1.5;
  int limiter_true_peak_oversample = 4;

  // ---------------- Source classification ----------------
  /// Flattened-crest runs (≥0.5 ms within 0.01 dB of peak) are ~0 in unpinned
  /// audio; any sustained occurrence means clipped / ceiling-pinned peaks.
  double clipped_min_flat_runs_per_min = 2.0;
  int clipped_min_flat_runs = 5;
  double clipped_min_sample_peak_dbfs = -3.0;
  double mastered_min_lufs = -11.0;
  double mastered_max_plr_db = 12.5;
  double mastered_min_near_peak_ratio = 0.15;
  double mastered_max_lra_lu = 5.0;
  double hot_min_lufs = -14.0;
  double open_min_crest_db = 12.0;
  double open_min_psr_db = 10.0;
  /// 808 location: share of (20–45) within (20–70) above/below these → deep / mid.
  double deep_sub_fraction = 0.65;
  double mid_808_fraction = 0.35;
  /// Low-end decay (median, ms) classes.
  double sustained_decay_ms = 300.0;
  double rhythmic_decay_ms = 150.0;
  double kick_overlap_high = 0.25;
  /// Vocal tone: presence(2.5–5k) vs 1–2.5k, dB (median over live frames).
  double dark_presence_db = -2.5;
  double dark_presence_full_db = -5.0;
  double bright_presence_db = -2.0;
  double bright_sibilance_p95 = 0.25;
  double wide_lf_corr = 0.90;
  /// Lossy detection: adjacent 1 kHz bands dropping by at least this much …
  double lossy_min_step_db = 20.0;
  /// … with the upper band at least this far below the 1–4 kHz reference.
  double lossy_min_depth_db = 35.0;
  /// Adaptive subsonic HPF: engage only when measured content below 20 Hz is
  /// significant. Removing < 0.5 % of the energy changes RMS by < 0.02 dB, while
  /// the filter's phase rotation raised true peak by 0.8–2.4 dB on the Trap refs.
  double subsonic_min_share = 0.005;
  /// DC offset above this (dBFS) also engages the HPF.
  double subsonic_dc_threshold_dbfs = -60.0;

  // ---------------- Loudness search ----------------
  /// Search window (not targets). Each source stops where its own gates fail.
  double search_floor_lufs = -11.0;
  double search_ceiling_lufs = -6.5;
  double search_step_db = 0.5;
  int search_max_candidates = 28;
  int search_max_backoffs_per_step = 3;
  double search_excerpt_s = 30.0;
  double search_preroll_s = 2.0;
  /// Experimental (Phase 3D R8): local-transient-aware search — when limiter
  /// stress (and kick_rise) soft gates fail, omit ClipperDeeper so search StopGain
  /// instead of deepening the clipper. Numeric gate thresholds unchanged.
  /// Default OFF — production remedies unchanged.
  bool search_local_transient_aware = false;
  double hot_max_extra_db = 4.0;
  double mastered_max_extra_db = 1.5;
  double clipped_max_extra_db = 2.0;
  double other_max_extra_db = 3.0;
  /// Fallback only (when no limiter-only reference is available): fixed loss limit.
  double mastered_max_loudness_loss_lu = 0.5;

  // ---- Source-relative protection (MASTERED_LIMITED, CLIPPED, lossy) ----
  // Reference = the source through the Trap limiter + true-peak safety only, at
  // unity gain: the least processing that meets the ceiling. The output is judged
  // against it, so unavoidable true-peak loss is accepted and re-mastering is not.
  /// Output may be at most this much quieter than the reference.
  double protected_below_ref_tolerance_lu = 0.3;
  /// Output may be at most this much louder than the reference …
  double protected_above_ref_allowance_lu = 0.3;
  /// … plus unused true-peak headroom of the input beyond this margin (pure level,
  /// no extra limiting), capped by mastered_max_extra_db.
  double protected_headroom_margin_db = 0.5;
  /// Maximum degradation versus the reference.
  double protected_max_crest_loss_db = 0.5;
  double protected_max_psr_loss_db = 0.5;
  double protected_max_crest400_p10_loss_db = 0.5;
  double protected_max_transient_extra_loss_db = 0.3;
  double protected_max_limiter_avg_extra_db = 0.5;
  double protected_max_limiter_p95_extra_db = 1.0;
  /// Marginal LUFS gained per dB of extra input gain; below → diminishing returns.
  double min_loudness_return_per_db = 0.4;
  int full_verify_max_backoffs = 4;

  // ---------------- Clipper (pre-limiter peak shaping) ----------------
  /// Clip ceiling = limiter ceiling + offset. Smaller offset = deeper clipping.
  /// Level index 0 = clipper off; 1..N map into this ladder.
  double clip_offsets_db[6] = {4.0, 3.0, 2.0, 1.5, 1.0, 0.5};
  int clip_max_level_open = 6;
  int clip_max_level_hot = 5;
  int clip_max_level_mastered = 3;
  int clip_max_level_clipped = 1;
  int clip_max_level_other = 3;
  int clip_start_level_open = 3;
  double clip_drive = 2.0;
  int clip_oversample = 4;
  /// Experimental (Phase 3B): hold the clipper's output TRUE peak at its ceiling
  /// with a sub-millisecond windowed gain around reconstructed overs.
  bool clip_true_peak_aware = false;
  double clip_tp_window_ms = 0.35;
  /// Experimental: TP-hold gain on LR4 low band only (see TrapClipperParams).
  /// Default OFF — broadband hold unchanged.
  bool clip_tp_lf_hold = false;
  double clip_tp_split_hz = 200.0;
  /// Experimental: kick-onset freeze of TP-hold (see TrapClipperParams). Default OFF.
  bool clip_tp_kick_freeze = false;
  double clip_tp_kick_freeze_ms = 12.0;
  double clip_tp_kick_freeze_amount = 1.0;
  /// Experimental (Phase 3D): asymmetric TP-hold (see TrapClipperParams). Default OFF.
  bool clip_tp_asym_hold = false;
  double clip_tp_asym_pre_ms = 0.05;

  // ---------------- 808 dynamics ----------------
  double dyn808_threshold_rel_db = -3.0;  // relative to band 10 ms envelope p90
  double dyn808_ratio = 2.0;
  double dyn808_attack_ms = 30.0;         // slow: lets the 808 attack through
  double dyn808_release_per_decay = 0.75; // release = k × measured decay p50
  double dyn808_release_min_ms = 80.0;
  double dyn808_release_max_ms = 500.0;
  double dyn808_max_gr_sustained_db = 3.0;
  double dyn808_max_gr_mixed_db = 2.0;
  double dyn808_max_gr_rhythmic_db = 1.5;
  double kick_duck_db = 1.0;

  // ---------------- Experimental sub-sustain duck (Phase 3D R9) ----------------
  /// Pre-clipper kick-keyed duck of 25–55 Hz only, lookahead, no makeup.
  /// Default OFF — production path unchanged.
  bool enable_sub_sustain_duck = false;
  double sub_sustain_duck_db = 3.5;
  double sub_sustain_lo_hz = 25.0;
  double sub_sustain_hi_hz = 55.0;
  double sub_sustain_lookahead_ms = 4.0;

  // ---------------- 808 harmonics ----------------
  double harm_body_target_share = 0.06;  // 120–250 Hz share below which harmonics help
  double harm_lowmid_guard_share = 0.06; // 250–500 Hz share above which harmonics halve
  double harm_max_amount = 0.25;         // harmonic level relative to 808 band envelope
  double harm_out_hp_hz = 100.0;
  double harm_out_lp_hz = 300.0;

  // ---------------- Glue (open premasters only) ----------------
  double glue_min_lra_lu = 7.0;
  double glue_min_psr_db = 10.0;
  double glue_threshold_rel_db = -2.0;  // relative to 400 ms RMS p90
  double glue_ratio = 1.5;
  double glue_max_gr_db = 2.0;
  double glue_sidechain_hpf_hz = 120.0;

  // ---------------- Transient restore ----------------
  double kick_restore_max_db = 2.0;
  double snare_restore_max_db = 1.0;
  double transient_loss_tolerance_db = 0.3;
  /// Input rise (dB) where restore starts backing off / is fully off.
  double kick_strong_rise_lo_db = 16.0;
  double kick_strong_rise_hi_db = 20.0;
  double snare_strong_rise_lo_db = 18.0;
  double snare_strong_rise_hi_db = 22.0;
  double restore_step_db = 0.5;

  // ---------------- Adaptive deep-sub extension (Phase 5) ----------------
  /// Max low-shelf boost at sub_ext_shelf_hz (Version C ceiling = +1.0 dB).
  double sub_ext_max_db = 1.0;
  double sub_ext_shelf_hz = 40.0;
  double sub_ext_shelf_q = 0.707;
  /// Minimum (sub+808) share of total energy to consider extension.
  double sub_ext_min_low_share = 0.20;
  /// Skip when already deep-sub dominant (deep_fraction ≥ this).
  double sub_ext_max_deep_fraction = 0.35;
  /// Skip when absolute 20–45 Hz share is not thin (≥ this).
  double sub_ext_max_sub_share = 0.12;
  double sub_ext_min_low_crest_db = 10.0;
  /// Midness = 1 when deep_fraction ≤ this.
  double sub_ext_deep_frac_full = 0.05;
  double sub_ext_kick_overlap_thresh = 0.40;
  double sub_ext_kick_overlap_scale = 0.75;
  double sub_ext_hot_cap_db = 0.50;
  /// Below this computed amount → treat as off.
  double sub_ext_min_amount_db = 0.15;
  double sub_ext_near_peak_open = 0.25;
  double sub_ext_near_peak_other = 0.40;

  // ---------------- Vocal presence / de-ess / air ----------------
  double presence_lift_max_db = 1.5;
  double presence_freq_hz = 3500.0;
  double presence_cut_max_db = 2.0;
  double deess_max_db = 3.0;
  double air_shelf_max_db = 1.0;
  double air_shelf_freq_hz = 10000.0;
  double air_max_share = 0.01;

  // ---------------- Mid saturation ----------------
  double midsat_drive = 1.0;
  double midsat_mix = 0.15;
  double midsat_lo_hz = 150.0;
  double midsat_hi_hz = 5000.0;
  double midsat_protect_hz = 7000.0;

  // ---------------- Character scale by source state ----------------
  double scale_open = 1.0;
  double scale_hot = 0.8;
  double scale_mastered = 0.5;
  double scale_clipped = 0.4;
  double scale_other = 0.6;

  // ---------------- Quality / safety gates ----------------
  double gate_limiter_max_gr_db = 6.0;
  double gate_limiter_avg_gr_db = 1.5;
  double gate_limiter_p95_gr_db = 3.0;
  double gate_limiter_pct_gt_6db = 0.5;
  double gate_psr_floor_db = 6.0;
  double gate_psr_max_drop_protected_db = 1.5;  // mastered / clipped inputs
  double gate_crest400_p10_floor_db = 5.5;
  double gate_crest400_p10_max_drop_db = 3.5;
  double gate_kick_rise_max_loss_db = 1.0;
  double gate_snap_rise_max_loss_db = 0.7;
  double gate_low_crest_max_drop_db = 3.0;
  double gate_low_pumping_max_db = 2.0;
  double gate_low_energy_max_loss_db = 1.0;
  double gate_lowmid_max_growth_db = 1.5;
  double gate_presence_max_growth_db = 1.0;  // beyond intentional lift
  double gate_sibilance_max_growth_db = 1.0;
  double gate_vocal_max_loss_db = 1.0;
  double gate_hf_max_excess_db = 1.0;        // beyond intentional air shelf
  double gate_above_cutoff_max_fill_db = 6.0;
  double gate_tp_safety_max_correction_db = 0.1;
  double gate_max_channel_balance_change_db = 0.25;

  /// Phase 2 development defaults.
  static TrapParameters make_dev_defaults() { return TrapParameters{}; }

  /// Range-checks every parameter; returns the first violation.
  [[nodiscard]] Status validate() const;
};

}  // namespace stemy::genres::trap
