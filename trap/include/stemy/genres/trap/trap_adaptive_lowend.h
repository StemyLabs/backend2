#pragma once

#include "stemy/genres/trap/trap_classifier.h"
#include "stemy/genres/trap/trap_metrics.h"
#include "stemy/genres/trap/trap_parameters.h"

#include <string>
#include <vector>

namespace stemy::genres::trap {

/// Result of the Phase 4 adaptive deep-sub extension decision (Version C ceiling).
struct AdaptiveSubExtensionDecision {
  bool activate = false;
  double amount_db = 0.0;
  double shelf_freq_hz = 40.0;
  double shelf_q = 0.707;
  double deep_fraction = 0.0;
  std::vector<std::string> reasons;
};

/// Pure decision: maps (metrics, classification, params) → shelf amount.
/// When `enable_adaptive_sub_extension` is false, always returns inactive.
[[nodiscard]] AdaptiveSubExtensionDecision decide_adaptive_sub_extension(
    const TrapMetrics& m, const TrapClassification& c, const TrapParameters& p);

}  // namespace stemy::genres::trap
