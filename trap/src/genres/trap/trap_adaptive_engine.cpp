#include "stemy/genres/trap/trap_adaptive_engine.h"

#include "stemy/genres/trap/trap_adaptive_lowend.h"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace stemy::genres::trap {
namespace {

double smoothstep(double lo, double hi, double x) {
  if (hi <= lo) return x >= hi ? 1.0 : 0.0;
  const double t = std::clamp((x - lo) / (hi - lo), 0.0, 1.0);
  return t * t * (3.0 - 2.0 * t);
}

}  // namespace

void apply_clip_level(TrapDecision& d, int level, const TrapParameters& p) {
  d.clip_level = std::clamp(level, 0, d.clip_max_level);
  d.clipper.enabled = p.enable_clipper && d.clip_level > 0;
  d.clipper.drive = p.clip_drive;
  d.clipper.oversample_factor = p.clip_oversample;
  d.clipper.true_peak_aware = p.clip_true_peak_aware;
  d.clipper.tp_window_ms = p.clip_tp_window_ms;
  d.clipper.tp_lf_hold = p.clip_tp_lf_hold;
  d.clipper.tp_split_hz = p.clip_tp_split_hz;
  d.clipper.tp_kick_freeze = p.clip_tp_kick_freeze;
  d.clipper.tp_kick_freeze_ms = p.clip_tp_kick_freeze_ms;
  d.clipper.tp_kick_freeze_amount = p.clip_tp_kick_freeze_amount;
  d.clipper.tp_asym_hold = p.clip_tp_asym_hold;
  d.clipper.tp_asym_pre_ms = p.clip_tp_asym_pre_ms;
  d.clipper.ceiling_dbfs =
      d.clip_level > 0 ? d.tp_ceiling_dbtp + p.clip_offsets_db[d.clip_level - 1] : 12.0;
}

double compute_restore_db(double measured_loss_db, double input_rise_db, double tolerance_db,
                          double max_db, double strong_lo_db, double strong_hi_db) {
  const double need = std::clamp(measured_loss_db - tolerance_db, 0.0, max_db);
  return need * (1.0 - smoothstep(strong_lo_db, strong_hi_db, input_rise_db));
}

double state_scale(SourceState s, const TrapParameters& p) {
  switch (s) {
    case SourceState::OpenPremaster: return p.scale_open;
    case SourceState::HotPremaster: return p.scale_hot;
    case SourceState::MasteredLimited: return p.scale_mastered;
    case SourceState::Clipped: return p.scale_clipped;
    case SourceState::Other: return p.scale_other;
  }
  return p.scale_other;
}

Status TrapAdaptiveEngine::decide(const TrapMetrics& m, const TrapClassification& c,
                                  const TrapParameters& p, TrapDecision& d) const {
  if (auto st = p.validate(); !st) return st;
  if (m.sample_rate == 0) return Status::Error("TrapAdaptiveEngine: metrics not computed");
  d = TrapDecision{};
  d.tp_ceiling_dbtp = p.tp_ceiling_dbtp;
  const double sr = static_cast<double>(m.sample_rate);
  const double scale = state_scale(c.state, p);
  auto note = [&](const std::ostringstream& os) { d.notes.push_back(os.str()); };

  // ---- Loudness search envelope (a window, never a target) ----
  const double to_floor = p.search_floor_lufs - m.lufs_i;
  const double to_ceiling = p.search_ceiling_lufs - m.lufs_i;
  switch (c.state) {
    case SourceState::OpenPremaster:
      d.base_gain_db = std::max(0.0, to_floor);
      d.max_gain_db = std::max(d.base_gain_db, to_ceiling);
      break;
    case SourceState::HotPremaster:
      d.base_gain_db = std::max(0.0, to_floor);
      d.max_gain_db = std::min(std::max(d.base_gain_db, to_ceiling),
                               d.base_gain_db + p.hot_max_extra_db);
      break;
    case SourceState::MasteredLimited:
      d.base_gain_db = 0.0;
      d.max_gain_db = p.mastered_max_extra_db;
      break;
    case SourceState::Clipped:
      d.base_gain_db = std::clamp(to_floor, 0.0, p.clipped_max_extra_db);
      d.max_gain_db = d.base_gain_db + p.clipped_max_extra_db;
      break;
    case SourceState::Other:
      d.base_gain_db = std::clamp(to_floor, 0.0, 12.0);
      d.max_gain_db = std::min(std::max(d.base_gain_db, to_ceiling),
                               d.base_gain_db + p.other_max_extra_db);
      break;
  }
  d.max_gain_db = std::min(std::max(d.max_gain_db, d.base_gain_db), 24.0);
  d.input_gain_db = d.base_gain_db;
  {
    std::ostringstream os;
    os << "loudness: state=" << to_string(c.state) << " base_gain=" << d.base_gain_db
       << " max_gain=" << d.max_gain_db << " (search window " << p.search_floor_lufs << ".."
       << p.search_ceiling_lufs << " LUFS; not a target)";
    note(os);
  }

  // ---- Subsonic HPF / mono bass (no fixed 808 cut) ----
  // Adaptive subsonic HPF: a fixed HPF phase-rotates the 808 and re-inflates
  // peaks, so it only engages when there is subsonic content or DC to remove.
  const bool subsonic = m.share_below_20hz >= p.subsonic_min_share ||
                        m.dc_offset_dbfs >= p.subsonic_dc_threshold_dbfs;
  d.low_end.enabled = true;
  d.low_end.highpass_enabled = p.enable_subsonic_hpf && subsonic;
  {
    std::ostringstream os;
    os << "subsonic HPF: " << (d.low_end.highpass_enabled ? "on" : "off")
       << " (below-20Hz share " << m.share_below_20hz << ", DC " << m.dc_offset_dbfs << " dBFS)";
    note(os);
  }
  d.low_end.highpass_freq_hz = c.band_808 == Band808::DeepSub ? 16.0 : 20.0;
  d.low_end.highpass_q = 0.7071;
  d.low_end.bass_mono_enabled = c.wide_low_end;
  d.low_end.bass_mono_freq_hz = 100.0;

  // ---- Adaptive deep-sub extension (Phase 5; default off) ----
  // When disabled, leave shelf fields at LowEndControl defaults (inactive).
  d.low_end.shelf_enabled = false;
  d.low_end.shelf_gain_db = 0.0;
  if (p.enable_adaptive_sub_extension) {
    const auto sub_ext = decide_adaptive_sub_extension(m, c, p);
    d.low_end.shelf_enabled = sub_ext.activate;
    d.low_end.shelf_freq_hz = sub_ext.shelf_freq_hz;
    d.low_end.shelf_q = sub_ext.shelf_q;
    d.low_end.shelf_gain_db = sub_ext.activate ? sub_ext.amount_db : 0.0;
    for (const auto& r : sub_ext.reasons) {
      d.notes.push_back(std::string("adaptive_sub_ext: ") + r);
    }
  }

  // ---- 808 dynamics on the detected band ----
  double band_ref = m.band_20_75_p90_dbfs;
  switch (c.band_808) {
    case Band808::DeepSub:
      d.dyn808.lo_hz = 20.0, d.dyn808.hi_hz = 50.0, band_ref = m.band_20_50_p90_dbfs;
      break;
    case Band808::Mid808:
      d.dyn808.lo_hz = 40.0, d.dyn808.hi_hz = 75.0, band_ref = m.band_40_75_p90_dbfs;
      break;
    case Band808::Split:
      d.dyn808.lo_hz = 20.0, d.dyn808.hi_hz = 75.0;
      break;
  }
  const double max_gr = c.sustain == LowSustain::Sustained ? p.dyn808_max_gr_sustained_db
                        : c.sustain == LowSustain::Rhythmic ? p.dyn808_max_gr_rhythmic_db
                                                              : p.dyn808_max_gr_mixed_db;
  d.dyn808.enabled = p.enable_808_dynamics && max_gr * scale > 0.05;
  d.dyn808.threshold_dbfs = band_ref + p.dyn808_threshold_rel_db;
  d.dyn808.ratio = p.dyn808_ratio;
  d.dyn808.attack_ms = p.dyn808_attack_ms;
  d.dyn808.release_ms = std::clamp(p.dyn808_release_per_decay * m.low_decay_p50_ms,
                                   p.dyn808_release_min_ms, p.dyn808_release_max_ms);
  d.dyn808.max_gr_db = max_gr * scale;
  d.dyn808.auto_makeup = true;  // control 808 dynamics without lowering its level
  d.dyn808.kick_duck_enabled = c.kick_808_overlap_high && p.kick_duck_db * scale > 0.05;
  d.dyn808.kick_duck_db = d.dyn808.kick_duck_enabled ? p.kick_duck_db * scale : 0.0;
  d.dyn808.kick_level_gate_dbfs = m.kick_band_p95_dbfs - 6.0;  // source-referred
  {
    std::ostringstream os;
    os << "808 dynamics: band " << d.dyn808.lo_hz << "-" << d.dyn808.hi_hz
       << " Hz thr=" << d.dyn808.threshold_dbfs << " dBFS(src) ratio=" << d.dyn808.ratio
       << " attack=" << d.dyn808.attack_ms << "ms release=" << d.dyn808.release_ms
       << "ms (decay p50 " << m.low_decay_p50_ms << "ms) max_gr=" << d.dyn808.max_gr_db
       << " kick_duck=" << d.dyn808.kick_duck_db;
    note(os);
  }

  // ---- Experimental R9: pre-clipper sub-sustain duck (no makeup) ----
  d.sub_sustain_duck.enabled = p.enable_sub_sustain_duck && p.sub_sustain_duck_db > 0.05;
  d.sub_sustain_duck.duck_db = d.sub_sustain_duck.enabled ? p.sub_sustain_duck_db : 0.0;
  d.sub_sustain_duck.lo_hz = p.sub_sustain_lo_hz;
  d.sub_sustain_duck.hi_hz = p.sub_sustain_hi_hz;
  d.sub_sustain_duck.lookahead_ms = p.sub_sustain_lookahead_ms;
  d.sub_sustain_duck.kick_level_gate_dbfs = m.kick_band_p95_dbfs - 6.0;  // source-referred
  if (d.sub_sustain_duck.enabled) {
    std::ostringstream os;
    os << "sub_sustain_duck: " << d.sub_sustain_duck.lo_hz << "-" << d.sub_sustain_duck.hi_hz
       << " Hz depth=" << d.sub_sustain_duck.duck_db
       << " dB lookahead=" << d.sub_sustain_duck.lookahead_ms << " ms (experimental)";
    note(os);
  }

  // ---- 808 harmonics (only when 120–250 Hz body is thin) ----
  {
    double h = 0.0;
    if (m.share_body_120_250 < p.harm_body_target_share) {
      h = (p.harm_body_target_share - m.share_body_120_250) / p.harm_body_target_share;
    }
    if (m.share_lowmid_250_500 > p.harm_lowmid_guard_share) h *= 0.5;
    const double amount = std::clamp(p.harm_max_amount * h * scale, 0.0, 0.5);
    d.harmonics.enabled = p.enable_808_harmonics && amount >= 0.01;
    d.harmonics.amount = d.harmonics.enabled ? amount : 0.0;
    d.harmonics.src_lo_hz = d.dyn808.lo_hz;
    d.harmonics.src_hi_hz = d.dyn808.hi_hz;
    d.harmonics.out_hp_hz = p.harm_out_hp_hz;
    d.harmonics.out_lp_hz = p.harm_out_lp_hz;
    std::ostringstream os;
    os << "808 harmonics: body_share=" << m.share_body_120_250
       << " lowmid_share=" << m.share_lowmid_250_500 << " amount=" << d.harmonics.amount;
    note(os);
  }

  // ---- Glue: genuinely open premasters only ----
  d.glue.enabled = p.enable_glue && c.state == SourceState::OpenPremaster &&
                   m.lra_lu >= p.glue_min_lra_lu && m.psr_db >= p.glue_min_psr_db;
  d.glue.threshold_dbfs = m.rms400_p90_dbfs + p.glue_threshold_rel_db;
  d.glue.ratio = p.glue_ratio;
  d.glue.max_gr_db = p.glue_max_gr_db * scale;
  d.glue.sidechain_hpf_hz = p.glue_sidechain_hpf_hz;
  {
    std::ostringstream os;
    os << "glue: " << (d.glue.enabled ? "on" : "off") << " lra=" << m.lra_lu
       << " psr=" << m.psr_db << " thr=" << d.glue.threshold_dbfs << " dBFS(src)";
    note(os);
  }

  // ---- Transient restore: calibrated later from measured chain loss ----
  d.transient.enabled = p.enable_transient_restore;
  d.transient.kick_restore_db = 0.0;
  d.transient.snare_restore_db = 0.0;

  // ---- Vocal presence / de-ess / air ----
  const double bw = c.usable_bandwidth_hz;
  d.tone_eq.enabled = true;
  d.presence_cut.lo_hz = 2500.0, d.presence_cut.hi_hz = 5000.0;
  d.presence_cut.attack_ms = 5.0, d.presence_cut.release_ms = 80.0, d.presence_cut.ratio = 3.0;
  d.deess.lo_hz = 5000.0;
  d.deess.hi_hz = std::min({10000.0, 0.45 * sr, std::max(6000.0, bw - 500.0)});
  d.deess.attack_ms = 2.0, d.deess.release_ms = 60.0, d.deess.ratio = 4.0;
  if (p.enable_vocal_presence) {
    switch (c.vocal_tone) {
      case VocalTone::Dark: {
        const double t = std::clamp((p.dark_presence_db - m.presence_vs_lowmid_p50_db) /
                                        (p.dark_presence_db - p.dark_presence_full_db),
                                    0.0, 1.0);
        d.presence_lift_db = p.presence_lift_max_db * t;
        d.presence_cut.enabled = true;
        d.presence_cut.threshold_dbfs = m.presence_p95_dbfs + d.presence_lift_db + 1.0;
        d.presence_cut.max_gr_db = 1.0;
        break;
      }
      case VocalTone::Bright:
        d.presence_cut.enabled = true;
        d.presence_cut.threshold_dbfs = m.presence_p95_dbfs - 2.0;
        d.presence_cut.max_gr_db = p.presence_cut_max_db;
        d.deess.enabled = true;
        d.deess.threshold_dbfs = m.sibilance_p95_dbfs - 3.0;
        d.deess.max_gr_db = p.deess_max_db;
        break;
      case VocalTone::Neutral:
        d.presence_cut.enabled = true;
        d.presence_cut.threshold_dbfs = m.presence_p95_dbfs;
        d.presence_cut.max_gr_db = 1.0;
        d.deess.enabled = true;
        d.deess.threshold_dbfs = m.sibilance_p95_dbfs;
        d.deess.max_gr_db = 0.5 * p.deess_max_db;
        break;
    }
  }
  // Protected sources get lighter subtractive vocal control (it also costs loudness).
  d.presence_cut.max_gr_db *= std::min(1.0, scale);
  d.deess.max_gr_db *= std::min(1.0, scale);
  if (d.presence_lift_db > 0.05) {
    d.tone_eq.bands[0] = {true, dsp::EqBandType::Peaking, p.presence_freq_hz, 0.8,
                          d.presence_lift_db};
  }
  if (p.enable_air_shelf && !c.lossy && c.vocal_tone == VocalTone::Dark &&
      m.share_air_8k_16k < p.air_max_share) {
    d.air_gain_db = p.air_shelf_max_db * std::min(1.0, scale);
    d.tone_eq.bands[1] = {true, dsp::EqBandType::HighShelf, p.air_shelf_freq_hz, 0.7071,
                          d.air_gain_db};
  }
  {
    std::ostringstream os;
    os << "vocal: tone=" << to_string(c.vocal_tone) << " lift=" << d.presence_lift_db
       << " presence_cut=" << (d.presence_cut.enabled ? d.presence_cut.max_gr_db : 0.0)
       << " deess=" << (d.deess.enabled ? d.deess.max_gr_db : 0.0) << " air=" << d.air_gain_db
       << (c.lossy ? " (lossy: no air)" : "");
    note(os);
  }

  // ---- Mid saturation (band-limited, treble protected) ----
  d.midsat.enabled = p.enable_mid_saturation && p.midsat_mix * scale > 0.005;
  d.midsat.drive = p.midsat_drive;
  d.midsat.mix = p.midsat_mix * scale;
  d.midsat.protect_hz = std::min({p.midsat_protect_hz, 0.5 * bw, 0.45 * sr});
  d.midsat.hi_hz = std::min(p.midsat_hi_hz, 0.8 * d.midsat.protect_hz);
  d.midsat.lo_hz = p.midsat_lo_hz;
  {
    std::ostringstream os;
    os << "mid saturation: drive=" << d.midsat.drive << " mix=" << d.midsat.mix << " band "
       << d.midsat.lo_hz << "-" << d.midsat.hi_hz << " protect=" << d.midsat.protect_hz;
    note(os);
  }

  // ---- Clipper ladder (reduced/bypassed on clipped sources) ----
  switch (c.state) {
    case SourceState::OpenPremaster: d.clip_max_level = p.clip_max_level_open; break;
    case SourceState::HotPremaster: d.clip_max_level = p.clip_max_level_hot; break;
    case SourceState::MasteredLimited: d.clip_max_level = p.clip_max_level_mastered; break;
    case SourceState::Clipped:
      d.clip_max_level = m.flat_top_runs_per_min >= 5.0 * p.clipped_min_flat_runs_per_min
                             ? 0
                             : p.clip_max_level_clipped;
      break;
    case SourceState::Other: d.clip_max_level = p.clip_max_level_other; break;
  }
  if (!p.enable_clipper) d.clip_max_level = 0;
  const int start = c.state == SourceState::OpenPremaster ? p.clip_start_level_open : 1;
  apply_clip_level(d, std::min(start, d.clip_max_level), p);
  {
    std::ostringstream os;
    os << "clipper: level=" << d.clip_level << "/" << d.clip_max_level
       << " ceiling=" << d.clipper.ceiling_dbfs << " dBFS"
       << (d.clipper.true_peak_aware ? " (true-peak-aware)" : "");
    note(os);
  }

  // ---- Limiter (shared ISP-aware limiter; Trap ceiling offset recovers margin) ----
  d.limiter.enabled = true;
  d.limiter.ceiling_dbfs = p.tp_ceiling_dbtp + p.limiter_ceiling_offset_db;
  double state_release = 0.0;
  switch (c.state) {
    case SourceState::OpenPremaster: state_release = p.limiter_release_open_ms; break;
    case SourceState::HotPremaster: state_release = p.limiter_release_hot_ms; break;
    case SourceState::MasteredLimited: state_release = p.limiter_release_mastered_ms; break;
    case SourceState::Clipped: state_release = p.limiter_release_clipped_ms; break;
    case SourceState::Other: state_release = p.limiter_release_other_ms; break;
  }
  d.limiter.release_ms = state_release > 0.0 ? state_release : p.limiter_release_ms;
  {
    std::ostringstream os;
    os << "limiter: ceiling " << d.limiter.ceiling_dbfs << " dBFS (ISP-aware), release "
       << d.limiter.release_ms << " ms" << (state_release > 0.0 ? " (state-specific)" : "");
    note(os);
  }
  d.limiter.lookahead_ms = p.limiter_lookahead_ms;
  d.limiter.true_peak_aware = true;
  d.limiter.true_peak_oversample = p.limiter_true_peak_oversample;
  return Status::Ok();
}

}  // namespace stemy::genres::trap
