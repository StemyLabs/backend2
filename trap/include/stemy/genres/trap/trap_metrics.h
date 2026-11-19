#pragma once

#include "stemy/analysis/analysis_result.h"
#include "stemy/audio/audio_buffer.h"
#include "stemy/core/status.h"

#include <cstdint>
#include <vector>

namespace stemy::genres::trap {

/// Trap-specific measurements (source classification + quality gates).
/// Computed on the Mid signal unless noted. Values marked "proxy" are
/// approximations derived from band envelopes, not ground truth.
struct TrapMetrics {
  double duration_s = 0.0;
  std::uint32_t sample_rate = 0;

  // ---- From the shared AnalysisPipeline (engine-authoritative) ----
  double lufs_i = -70.0;
  double true_peak_dbtp = -120.0;
  double sample_peak_dbfs = -120.0;
  double rms_dbfs = -120.0;
  double crest_db = 0.0;
  double stereo_correlation = 1.0;
  double lf_correlation = 1.0;

  // ---- Loudness distribution ----
  double st_max_lufs = -70.0;
  double st_p50_lufs = -70.0;
  double lra_lu = 0.0;
  double psr_db = 0.0;  // true peak − max short-term loudness
  double plr_db = 0.0;  // true peak − integrated loudness

  // ---- Density ----
  double crest400_p10_db = 0.0;
  double crest400_p50_db = 0.0;
  double crest400_p90_db = 0.0;
  double near_peak_frame_ratio = 0.0;  // 50 ms frames within 1 dB of file peak
  int flat_top_runs = 0;               // runs within 0.01 dB of peak lasting ≥ 0.5 ms
  double flat_top_runs_per_min = 0.0;
  double rms400_p90_dbfs = -120.0;

  // ---- Long-term spectrum (shares of 20 Hz–16 kHz Mid power) ----
  double share_sub_20_45 = 0.0;
  double share_808_45_70 = 0.0;
  double share_lowbass_70_120 = 0.0;
  double share_body_120_250 = 0.0;
  double share_lowmid_250_500 = 0.0;
  double share_mid_500_2k = 0.0;
  double share_presence_2k_5k = 0.0;
  double share_highmid_5k_8k = 0.0;
  double share_air_8k_16k = 0.0;
  double low_peak_hz = 0.0;  // dominant 25–100 Hz PSD peak
  /// Mid energy 1–20 Hz as a fraction of 1 Hz–16 kHz (subsonic content).
  double share_below_20hz = 0.0;
  /// |mean| of both channels, dBFS (DC offset).
  double dc_offset_dbfs = -120.0;
  double low_vs_rest_db = 0.0;       // 20–120 Hz vs 120 Hz–16 kHz
  double lowmid_vs_mids_db = 0.0;    // 250–500 Hz vs 500 Hz–5 kHz
  /// 1 kHz band levels (index k = k..k+1 kHz) relative to the 1–4 kHz mean, dB.
  std::vector<double> khz_band_rel_db;
  double hf_cutoff_hz = 0.0;  // 0 = no lossy brick-wall detected
  bool lossy_cutoff_detected = false;

  // ---- Low end (10 ms envelopes) ----
  double low_crest_db = 0.0;  // 20–120 Hz band signal peak/RMS
  double band_20_50_p90_dbfs = -120.0;
  double band_40_75_p90_dbfs = -120.0;
  double band_20_75_p90_dbfs = -120.0;
  double low_decay_p50_ms = 0.0;
  double low_decay_p75_ms = 0.0;
  double low_sustain_ratio = 0.0;       // proxy
  double low_onsets_per_s = 0.0;
  double kick_onsets_per_s = 0.0;
  double kick_rise_p50_db = 0.0;
  double kick_band_p95_dbfs = -120.0;   // 70–120 Hz 10 ms envelope p95
  double kick_sub_coincidence = 0.0;    // proxy
  double sub_env_std_db = 0.0;

  // ---- Transients ----
  double snap_onsets_per_s = 0.0;
  double snap_rise_p50_db = 0.0;

  // ---- Vocal / presence (50 ms frames) ----
  double vocal_rel_p50_db = 0.0;          // 300–4k vs full
  double presence_vs_lowmid_p50_db = 0.0; // 2.5–5k vs 1–2.5k
  double presence_share_p95 = 0.0;        // 2.5–5k / full
  double sibilance_share_p95 = 0.0;       // 5–10k / full
  /// Gate-side ratios referenced to the vocal band (immune to 808 level changes).
  double presence_rel_vocal_p95 = 0.0;    // 2.5–5k / 0.3–2.5k
  double sibilance_rel_vocal_p95 = 0.0;   // 5–10k / 0.3–5k
  double presence_p95_dbfs = -120.0;      // 2.5–5k band level
  double sibilance_p95_dbfs = -120.0;     // 5–10k band level

  // ---- Retained series for paired input/output comparison ----
  std::vector<float> env_low_db;   // 20–120 Hz, 10 ms
  std::vector<float> env_kick_db;  // 70–120 Hz, 10 ms
  std::vector<float> env_snap_db;  // 1.5–8 kHz, 10 ms
  std::vector<int> kick_onsets;    // frame indices into env_kick_db
  std::vector<int> snap_onsets;    // frame indices into env_snap_db
};

/// `base` must be the shared AnalysisPipeline result for the same buffer.
[[nodiscard]] Status compute_trap_metrics(const audio::AudioBuffer& buffer,
                                          std::uint32_t sample_rate,
                                          const analysis::AnalysisResult& base,
                                          double lossy_min_step_db,
                                          double lossy_min_depth_db,
                                          TrapMetrics& out);

/// Paired input → output comparison (same frame alignment required).
struct TrapDelta {
  double lufs_change = 0.0;
  double kick_rise_loss_db = 0.0;  // median over input kick onsets (+ = lost)
  double snap_rise_loss_db = 0.0;
  int kick_pairs = 0;
  int snap_pairs = 0;
  /// Experimental local-transient proxies (kick-envelope crest at input onsets).
  /// Mean / p90 of (in_crest − out_crest); higher = more attack lost. Not a gate.
  double local_crest_drop_mean_db = 0.0;
  double local_crest_drop_p90_db = 0.0;
  int local_crest_events = 0;
  double low_pumping_db = 0.0;     // robust std of (out − in) 20–120 Hz envelope
  double low_crest_change_db = 0.0;
  double low_energy_change_db = 0.0;   // (20–120 vs rest) change
  double lowmid_growth_db = 0.0;       // (250–500 vs 500–5k) change
  double presence_growth_db = 0.0;     // (2.5–5k vs 0.3–2.5k) p95 change
  double sibilance_growth_db = 0.0;    // (5–10k vs 0.3–5k) p95 change
  double vocal_change_db = 0.0;
  double hf_change_db = 0.0;           // 6 kHz…(12 kHz | cutoff) relative level change
  double above_cutoff_fill_db = 0.0;   // only when input is lossy
};

[[nodiscard]] TrapDelta compare_trap_metrics(const TrapMetrics& in, const TrapMetrics& out);

/// Rise (dB) at onset frame `i`: peak within 60 ms minus min of the prior 50 ms.
[[nodiscard]] double onset_rise_db(const std::vector<float>& env_db, int i);

}  // namespace stemy::genres::trap
