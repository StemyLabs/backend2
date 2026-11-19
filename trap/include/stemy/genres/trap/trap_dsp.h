#pragma once

#include "stemy/audio/audio_buffer.h"
#include "stemy/core/status.h"
#include "stemy/genres/trap/trap_band_filter.h"

#include <cstdint>
#include <vector>

namespace stemy::genres::trap {

// All stages are stereo-linked (detection on Mid, identical gain on L/R) and
// exactly transparent when their amount is zero / disabled.

// ---------------------------------------------------------------------------
// Dynamic band: downward control of one band, applied as x + (g−1)·band(x).
// Used for 808 dynamics (with optional kick-keyed duck), presence cut, de-ess.
// ---------------------------------------------------------------------------
struct DynamicBandParams {
  bool enabled = false;
  double lo_hz = 20.0;
  double hi_hz = 70.0;
  double threshold_dbfs = 0.0;  // absolute detector level (band RMS, dBFS)
  double ratio = 2.0;
  double attack_ms = 30.0;
  double release_ms = 200.0;
  double max_gr_db = 3.0;
  /// Energy-preserving makeup (two-pass): controls band dynamics without
  /// lowering the band's overall level. Used for the 808; not for de-essing.
  bool auto_makeup = false;
  bool kick_duck_enabled = false;
  double kick_duck_db = 0.0;
  double kick_lo_hz = 70.0;
  double kick_hi_hz = 120.0;
  double kick_sensitivity_db = 2.0;  // onset beyond the detector dead zone
  /// Kick-band level (dBFS, 5 ms power envelope) required before an onset can
  /// duck: 808 leakage into the kick band sits well below real kick hits.
  double kick_level_gate_dbfs = -30.0;
};

struct DynamicBandTelemetry {
  double max_gr_db = 0.0;
  double avg_gr_active_db = 0.0;
  double pct_active = 0.0;  // % of frames with GR > 0.1 dB
  double max_duck_db = 0.0;
  double makeup_db = 0.0;
};

class TrapDynamicBand {
public:
  [[nodiscard]] Status prepare(std::uint32_t sample_rate, const DynamicBandParams& params);
  [[nodiscard]] Status process(audio::AudioBuffer& buffer);
  [[nodiscard]] const DynamicBandTelemetry& telemetry() const { return tel_; }

private:
  DynamicBandParams p_{};
  double sr_ = 0.0;
  DynamicBandTelemetry tel_{};
};

// ---------------------------------------------------------------------------
// Experimental (Phase 3D R9): kick-keyed duck of a SUB/sustain band only, with
// short lookahead and NO auto-makeup. Creates headroom under the kick tip before
// the TP-aware clipper. Distinct from dyn808 kick_duck (same-band + makeup).
// ---------------------------------------------------------------------------
struct SubSustainDuckParams {
  bool enabled = false;
  double duck_db = 3.5;
  double lo_hz = 25.0;
  double hi_hz = 55.0;
  double kick_lo_hz = 70.0;
  double kick_hi_hz = 120.0;
  double kick_sensitivity_db = 2.0;
  double kick_level_gate_dbfs = -30.0;  // source-referred; chain adds input gain
  double lookahead_ms = 4.0;
  double attack_ms = 1.0;
  double release_ms = 50.0;
};

struct SubSustainDuckTelemetry {
  double max_duck_db = 0.0;
  double avg_duck_active_db = 0.0;
  double pct_active = 0.0;
};

class TrapSubSustainDuck {
public:
  [[nodiscard]] Status prepare(std::uint32_t sample_rate, const SubSustainDuckParams& params);
  [[nodiscard]] Status process(audio::AudioBuffer& buffer);
  [[nodiscard]] const SubSustainDuckTelemetry& telemetry() const { return tel_; }

private:
  SubSustainDuckParams p_{};
  double sr_ = 0.0;
  SubSustainDuckTelemetry tel_{};
};

// ---------------------------------------------------------------------------
// 808 harmonics: Chebyshev T2/T3 on the envelope-normalised 808 band, placed in
// out_hp..out_lp (default 100–300 Hz). Adds translation without low boost.
// ---------------------------------------------------------------------------
struct HarmonicsParams {
  bool enabled = false;
  double src_lo_hz = 20.0;
  double src_hi_hz = 75.0;
  double amount = 0.0;  // harmonic level relative to the 808 band envelope (0..0.5)
  double weight_2nd = 0.6;
  double weight_3rd = 0.4;
  double out_hp_hz = 100.0;
  double out_lp_hz = 300.0;
};

struct HarmonicsTelemetry {
  double added_rms_rel_db = -120.0;  // added signal RMS relative to input Mid RMS
};

class TrapHarmonics {
public:
  [[nodiscard]] Status prepare(std::uint32_t sample_rate, const HarmonicsParams& params);
  [[nodiscard]] Status process(audio::AudioBuffer& buffer);
  [[nodiscard]] const HarmonicsTelemetry& telemetry() const { return tel_; }

private:
  HarmonicsParams p_{};
  double sr_ = 0.0;
  HarmonicsTelemetry tel_{};
};

// ---------------------------------------------------------------------------
// Transient restore: band-limited onset boost for kick (low band) and snare
// (1.5–8 kHz). Amounts come from measured chain-induced loss, not a fixed boost.
// ---------------------------------------------------------------------------
struct TransientRestoreParams {
  bool enabled = false;
  double kick_restore_db = 0.0;
  double snare_restore_db = 0.0;
  double kick_lo_hz = 50.0;
  double kick_hi_hz = 150.0;
  double snare_lo_hz = 1500.0;
  double snare_hi_hz = 8000.0;
  double sensitivity_db = 3.0;  // onset dB (beyond dead zone) for full restore
};

class TrapTransientRestore {
public:
  [[nodiscard]] Status prepare(std::uint32_t sample_rate, const TransientRestoreParams& params);
  [[nodiscard]] Status process(audio::AudioBuffer& buffer);
  [[nodiscard]] double max_kick_boost_db() const { return max_kick_; }
  [[nodiscard]] double max_snare_boost_db() const { return max_snare_; }

private:
  void process_band(audio::AudioBuffer& buffer, double lo, double hi, double restore_db,
                    double& max_boost);
  TransientRestoreParams p_{};
  double sr_ = 0.0;
  double max_kick_ = 0.0;
  double max_snare_ = 0.0;
};

// ---------------------------------------------------------------------------
// Glue: RMS bus compressor with side-chain HPF (808 cannot drive it).
// ---------------------------------------------------------------------------
struct GlueParams {
  bool enabled = false;
  double threshold_dbfs = -12.0;
  double ratio = 1.5;
  double attack_ms = 30.0;
  double release_ms = 250.0;
  double knee_db = 6.0;
  double max_gr_db = 2.0;
  double sidechain_hpf_hz = 120.0;
};

class TrapGlue {
public:
  [[nodiscard]] Status prepare(std::uint32_t sample_rate, const GlueParams& params);
  [[nodiscard]] Status process(audio::AudioBuffer& buffer);
  [[nodiscard]] const DynamicBandTelemetry& telemetry() const { return tel_; }

private:
  GlueParams p_{};
  double sr_ = 0.0;
  DynamicBandTelemetry tel_{};
};

// ---------------------------------------------------------------------------
// Mid saturation: shared dsp::Saturation on a band-limited copy; only the
// saturation delta is added back, low-passed at protect_hz (treble protected).
// ---------------------------------------------------------------------------
struct MidSaturationParams {
  bool enabled = false;
  double drive = 0.0;
  double mix = 0.0;
  double lo_hz = 150.0;
  double hi_hz = 5000.0;
  double protect_hz = 7000.0;
};

class TrapMidSaturation {
public:
  [[nodiscard]] Status prepare(std::uint32_t sample_rate, const MidSaturationParams& params);
  [[nodiscard]] Status process(audio::AudioBuffer& buffer);

private:
  MidSaturationParams p_{};
  double sr_ = 0.0;
};

// ---------------------------------------------------------------------------
// Clipper: shared dsp::SoftPeakRounder in delta form. The shared rounder's
// oversampling (linear interp + box decimation) low-passes every sample; here
// only the clipping difference is applied, so unclipped samples are bit-exact.
// ---------------------------------------------------------------------------
struct TrapClipperParams {
  bool enabled = false;
  double ceiling_dbfs = 3.0;
  double drive = 2.0;
  int oversample_factor = 4;
  /// Experimental: after soft clipping, hold the reconstructed (4× windowed-sinc)
  /// TRUE peak at ceiling_dbfs with a short windowed gain around each over.
  /// The soft rounder may overshoot its ceiling by up to ~1.2 dB and clipping
  /// creates inter-sample peaks; without this the limiter has to remove them.
  bool true_peak_aware = false;
  double tp_window_ms = 0.35;
  /// Experimental: apply the TP-hold gain envelope to an LR4 low band only
  /// (split at tp_split_hz), leaving the high band unducked. Default false =
  /// legacy broadband hold. Downstream limiter + TruePeakSafety still enforce TP.
  bool tp_lf_hold = false;
  double tp_split_hz = 200.0;
  /// Experimental: after computing broadband (or Lo-band) hold gain g, freeze
  /// hold toward unity for tp_kick_freeze_ms after a kick-band onset so the
  /// attack tip is not window-ducked. Default false. Mutually exclusive intent
  /// with tp_lf_hold (freeze uses broadband apply path).
  bool tp_kick_freeze = false;
  double tp_kick_freeze_ms = 12.0;
  double tp_kick_freeze_amount = 1.0;  // 1 = full freeze (g_eff→1), 0 = off
  /// Experimental (Phase 3D): asymmetric TP-hold window — much less pre-peak
  /// ducking so the attack ramp is preserved. Default false = legacy symmetric
  /// ±tp_window_ms. Ignored when tp_kick_freeze is on (freeze path unchanged).
  bool tp_asym_hold = false;
  /// Pre-peak side of the hold window when tp_asym_hold is true (ms).
  double tp_asym_pre_ms = 0.05;
};

struct TrapClipperTelemetry {
  double peak_before_dbfs = -120.0;
  double peak_after_dbfs = -120.0;
  double pct_samples_shaped = 0.0;
  double tp_after_clip_dbtp = -120.0;   // reconstructed, before the TP stage
  double tp_after_dbtp = -120.0;        // reconstructed, stage output
  double pct_samples_tp_shaped = 0.0;
};

class TrapClipper {
public:
  [[nodiscard]] Status prepare(std::uint32_t sample_rate, const TrapClipperParams& params);
  [[nodiscard]] Status process(audio::AudioBuffer& buffer);
  [[nodiscard]] const TrapClipperTelemetry& telemetry() const { return tel_; }

private:
  [[nodiscard]] Status hold_true_peak(audio::AudioBuffer& buffer);
  TrapClipperParams p_{};
  double sr_ = 0.0;
  TrapClipperTelemetry tel_{};
};

/// Max reconstructed |x| per frame (stereo): sample value and 4× windowed-sinc
/// inter-sample values toward the next frame. Shared by TrapClipper and tests.
[[nodiscard]] std::vector<float> reconstructed_peaks(const audio::AudioBuffer& buffer);

}  // namespace stemy::genres::trap
