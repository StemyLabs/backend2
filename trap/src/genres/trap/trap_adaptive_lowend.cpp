#include "stemy/genres/trap/trap_adaptive_lowend.h"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace stemy::genres::trap {
namespace {

double clamp01(double x) { return std::clamp(x, 0.0, 1.0); }

}  // namespace

AdaptiveSubExtensionDecision decide_adaptive_sub_extension(const TrapMetrics& m,
                                                           const TrapClassification& c,
                                                           const TrapParameters& p) {
  AdaptiveSubExtensionDecision out;
  out.shelf_freq_hz = p.sub_ext_shelf_hz;
  out.shelf_q = p.sub_ext_shelf_q;

  const double sub = m.share_sub_20_45;
  const double s808 = m.share_808_45_70;
  const double low = sub + s808;
  // Same deep_fraction definition as TrapClassification / Phase 4 prototype.
  out.deep_fraction = (low > 1e-12) ? (sub / low) : 0.5;

  if (!p.enable_adaptive_sub_extension) {
    out.reasons.emplace_back("skip: enable_adaptive_sub_extension=false");
    return out;
  }

  if (c.state == SourceState::MasteredLimited) {
    out.reasons.emplace_back("skip: protected state=MASTERED_LIMITED");
    return out;
  }
  if (c.state == SourceState::Clipped) {
    out.reasons.emplace_back("skip: protected state=CLIPPED");
    return out;
  }
  if (c.lossy) {
    out.reasons.emplace_back("skip: lossy source");
    return out;
  }

  if (low < p.sub_ext_min_low_share) {
    std::ostringstream os;
    os << "skip: insufficient 20–70 Hz energy (" << low << "<" << p.sub_ext_min_low_share << ")";
    out.reasons.push_back(os.str());
    return out;
  }

  if (out.deep_fraction >= p.sub_ext_max_deep_fraction) {
    std::ostringstream os;
    os << "skip: already deep-sub dominant (deep_frac=" << out.deep_fraction
       << "≥" << p.sub_ext_max_deep_fraction << ")";
    out.reasons.push_back(os.str());
    return out;
  }

  if (sub >= p.sub_ext_max_sub_share) {
    std::ostringstream os;
    os << "skip: absolute sub share not thin (" << sub << "≥" << p.sub_ext_max_sub_share << ")";
    out.reasons.push_back(os.str());
    return out;
  }

  if (m.low_crest_db < p.sub_ext_min_low_crest_db) {
    std::ostringstream os;
    os << "skip: low-end crest already low (" << m.low_crest_db << "<"
       << p.sub_ext_min_low_crest_db << ")";
    out.reasons.push_back(os.str());
    return out;
  }

  const double near_lim =
      (c.state == SourceState::OpenPremaster) ? p.sub_ext_near_peak_open : p.sub_ext_near_peak_other;
  if (m.near_peak_frame_ratio >= near_lim) {
    std::ostringstream os;
    os << "skip: near-peak density high (" << m.near_peak_frame_ratio << "≥" << near_lim << ")";
    out.reasons.push_back(os.str());
    return out;
  }

  const double thinness = clamp01((p.sub_ext_max_sub_share - sub) / p.sub_ext_max_sub_share);
  const double mid_den = p.sub_ext_max_deep_fraction - p.sub_ext_deep_frac_full;
  const double midness =
      mid_den > 0.0 ? clamp01((p.sub_ext_max_deep_fraction - out.deep_fraction) / mid_den) : 0.0;
  double amount = p.sub_ext_max_db * thinness * midness;
  {
    std::ostringstream os;
    os << "thinness=" << thinness << " midness=" << midness << " raw=" << amount;
    out.reasons.push_back(os.str());
  }

  if (m.kick_sub_coincidence > p.sub_ext_kick_overlap_thresh) {
    amount *= p.sub_ext_kick_overlap_scale;
    std::ostringstream os;
    os << "kick∩808 high (" << m.kick_sub_coincidence << ">" << p.sub_ext_kick_overlap_thresh
       << "): amount×" << p.sub_ext_kick_overlap_scale << " → " << amount;
    out.reasons.push_back(os.str());
  }

  if (c.state == SourceState::HotPremaster) {
    amount = std::min(amount, p.sub_ext_hot_cap_db);
    std::ostringstream os;
    os << "HOT_PREMASTER cap → " << amount;
    out.reasons.push_back(os.str());
  }

  if (amount < p.sub_ext_min_amount_db) {
    std::ostringstream os;
    os << "skip: amount " << amount << " < " << p.sub_ext_min_amount_db << " dB threshold";
    out.reasons.push_back(os.str());
    return out;
  }

  amount = std::min(amount, p.sub_ext_max_db);
  out.activate = true;
  out.amount_db = amount;
  {
    std::ostringstream os;
    os << "ACTIVATE +" << amount << " dB @ " << p.sub_ext_shelf_hz
       << " Hz (Version C ceiling " << p.sub_ext_max_db << ")";
    out.reasons.push_back(os.str());
  }
  return out;
}

}  // namespace stemy::genres::trap
