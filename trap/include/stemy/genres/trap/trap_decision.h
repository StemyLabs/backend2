#pragma once

#include "stemy/dsp/eq.h"
#include "stemy/dsp/limiter.h"
#include "stemy/dsp/low_end_control.h"
#include "stemy/genres/trap/trap_classifier.h"
#include "stemy/genres/trap/trap_dsp.h"

#include <string>
#include <vector>

namespace stemy::genres::trap {

/// Complete Trap processing decision for one render.
///
/// Dynamic-stage thresholds (dyn808 incl. kick gate, presence_cut, deess, glue) are
/// SOURCE-REFERRED: measured on the unprocessed input. TrapChain adds
/// input_gain_db when preparing, so stage behaviour is invariant to the
/// loudness search moving the input gain.
struct TrapDecision {
  double input_gain_db = 0.0;
  dsp::LowEndControlParams low_end{};
  DynamicBandParams dyn808{};
  /// Experimental R9: pre-clipper sub-sustain duck (default disabled).
  SubSustainDuckParams sub_sustain_duck{};
  HarmonicsParams harmonics{};
  GlueParams glue{};
  TransientRestoreParams transient{};
  dsp::EqParams tone_eq{};  // band 0: presence lift, band 1: air shelf
  DynamicBandParams presence_cut{};
  DynamicBandParams deess{};
  MidSaturationParams midsat{};
  int clip_level = 0;       // 0 = off, 1..6 → TrapParameters::clip_offsets_db
  int clip_max_level = 0;
  TrapClipperParams clipper{};
  dsp::LimiterParams limiter{};
  double tp_ceiling_dbtp = -1.0;

  // Search envelope (extra gain above base is bounded by max_gain_db).
  double base_gain_db = 0.0;
  double max_gain_db = 0.0;

  // Intentional tonal moves (gate allowances).
  double presence_lift_db = 0.0;
  double air_gain_db = 0.0;

  // Transient restore ceilings after strong-source back-off (set at calibration).
  double kick_restore_cap_db = 0.0;
  double snare_restore_cap_db = 0.0;

  std::vector<std::string> notes;
};

/// Sets clip level and the corresponding clipper ceiling (tp ceiling + offset).
void apply_clip_level(TrapDecision& d, int level, const TrapParameters& p);

/// Restore amount from measured chain-induced transient loss. Backs off as the
/// source's own transient rise gets strong (strong_lo → strong_hi = off).
[[nodiscard]] double compute_restore_db(double measured_loss_db, double input_rise_db,
                                        double tolerance_db, double max_db,
                                        double strong_lo_db, double strong_hi_db);

}  // namespace stemy::genres::trap
