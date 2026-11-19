#include "stemy/genres/trap/trap_classifier.h"

#include <sstream>

namespace stemy::genres::trap {

const char* to_string(SourceState s) {
  switch (s) {
    case SourceState::OpenPremaster: return "OPEN_PREMASTER";
    case SourceState::HotPremaster: return "HOT_PREMASTER";
    case SourceState::MasteredLimited: return "MASTERED_LIMITED";
    case SourceState::Clipped: return "CLIPPED";
    case SourceState::Other: return "OTHER";
  }
  return "OTHER";
}
const char* to_string(Band808 b) {
  switch (b) {
    case Band808::DeepSub: return "DEEP_SUB_20_45";
    case Band808::Mid808: return "MID_808_45_70";
    case Band808::Split: return "SPLIT";
  }
  return "SPLIT";
}
const char* to_string(LowSustain s) {
  switch (s) {
    case LowSustain::Sustained: return "SUSTAINED";
    case LowSustain::Mixed: return "MIXED";
    case LowSustain::Rhythmic: return "RHYTHMIC";
  }
  return "MIXED";
}
const char* to_string(VocalTone t) {
  switch (t) {
    case VocalTone::Dark: return "DARK";
    case VocalTone::Neutral: return "NEUTRAL";
    case VocalTone::Bright: return "BRIGHT";
  }
  return "NEUTRAL";
}

TrapClassification classify_trap_source(const TrapMetrics& m, const TrapParameters& p) {
  TrapClassification c;
  auto note = [&](const std::string& s) { c.reasons.push_back(s); };
  std::ostringstream os;

  // ---- Source state (priority: clipped > mastered > hot > open > other) ----
  const bool clipped = m.flat_top_runs_per_min >= p.clipped_min_flat_runs_per_min &&
                       m.flat_top_runs >= p.clipped_min_flat_runs &&
                       m.sample_peak_dbfs >= p.clipped_min_sample_peak_dbfs;
  const bool limited_shape = m.plr_db <= p.mastered_max_plr_db &&
                             (m.near_peak_frame_ratio >= p.mastered_min_near_peak_ratio ||
                              m.lra_lu <= p.mastered_max_lra_lu);
  const bool mastered = m.lufs_i >= p.mastered_min_lufs && limited_shape;
  const bool open = m.lufs_i < p.hot_min_lufs && m.crest_db >= p.open_min_crest_db &&
                    m.psr_db >= p.open_min_psr_db;
  if (clipped) {
    c.state = SourceState::Clipped;
    os << "state=CLIPPED flat_top_runs/min=" << m.flat_top_runs_per_min
       << " sample_peak=" << m.sample_peak_dbfs;
  } else if (mastered) {
    c.state = SourceState::MasteredLimited;
    os << "state=MASTERED_LIMITED lufs=" << m.lufs_i << " plr=" << m.plr_db
       << " near_peak=" << m.near_peak_frame_ratio << " lra=" << m.lra_lu;
  } else if (m.lufs_i >= p.hot_min_lufs) {
    c.state = SourceState::HotPremaster;
    os << "state=HOT_PREMASTER lufs=" << m.lufs_i << " (not limited-shaped)";
  } else if (open) {
    c.state = SourceState::OpenPremaster;
    os << "state=OPEN_PREMASTER lufs=" << m.lufs_i << " crest=" << m.crest_db
       << " psr=" << m.psr_db;
  } else {
    c.state = SourceState::Other;
    os << "state=OTHER lufs=" << m.lufs_i << " crest=" << m.crest_db << " psr=" << m.psr_db;
  }
  note(os.str());

  // ---- 808 location ----
  const double sub = m.share_sub_20_45, b808 = m.share_808_45_70;
  c.deep_sub_fraction = (sub + b808) > 0.0 ? sub / (sub + b808) : 0.5;
  if (c.deep_sub_fraction >= p.deep_sub_fraction) {
    c.band_808 = Band808::DeepSub;
  } else if (c.deep_sub_fraction <= p.mid_808_fraction) {
    c.band_808 = Band808::Mid808;
  } else {
    c.band_808 = Band808::Split;
  }
  {
    std::ostringstream s;
    s << "808=" << to_string(c.band_808) << " deep_fraction=" << c.deep_sub_fraction
      << " low_peak_hz=" << m.low_peak_hz;
    note(s.str());
  }

  // ---- Low-end sustain ----
  if (m.low_decay_p50_ms >= p.sustained_decay_ms) {
    c.sustain = LowSustain::Sustained;
  } else if (m.low_decay_p50_ms <= p.rhythmic_decay_ms) {
    c.sustain = LowSustain::Rhythmic;
  } else {
    c.sustain = LowSustain::Mixed;
  }
  c.kick_808_overlap_high = m.kick_sub_coincidence >= p.kick_overlap_high;
  c.wide_low_end = m.lf_correlation < p.wide_lf_corr;
  {
    std::ostringstream s;
    s << "sustain=" << to_string(c.sustain) << " decay_p50=" << m.low_decay_p50_ms
      << "ms kick_808_overlap=" << m.kick_sub_coincidence
      << (c.kick_808_overlap_high ? " (high)" : "") << " lf_corr=" << m.lf_correlation;
    note(s.str());
  }

  // ---- Vocal tone ----
  if (m.presence_vs_lowmid_p50_db >= p.bright_presence_db ||
      m.sibilance_share_p95 >= p.bright_sibilance_p95) {
    c.vocal_tone = VocalTone::Bright;
  } else if (m.presence_vs_lowmid_p50_db <= p.dark_presence_db) {
    c.vocal_tone = VocalTone::Dark;
  } else {
    c.vocal_tone = VocalTone::Neutral;
  }
  {
    std::ostringstream s;
    s << "vocal=" << to_string(c.vocal_tone) << " presence_vs_1k_2k5="
      << m.presence_vs_lowmid_p50_db << "dB sibilance_p95=" << m.sibilance_share_p95;
    note(s.str());
  }

  // ---- Lossy bandwidth ----
  c.lossy = m.lossy_cutoff_detected;
  c.usable_bandwidth_hz = c.lossy ? m.hf_cutoff_hz : 0.5 * m.sample_rate;
  {
    std::ostringstream s;
    s << "bandwidth=" << c.usable_bandwidth_hz << "Hz" << (c.lossy ? " (lossy cutoff)" : "");
    note(s.str());
  }
  return c;
}

}  // namespace stemy::genres::trap
