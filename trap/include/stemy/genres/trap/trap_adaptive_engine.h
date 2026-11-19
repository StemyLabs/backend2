#pragma once

#include "stemy/core/status.h"
#include "stemy/genres/trap/trap_classifier.h"
#include "stemy/genres/trap/trap_decision.h"
#include "stemy/genres/trap/trap_metrics.h"
#include "stemy/genres/trap/trap_parameters.h"

namespace stemy::genres::trap {

/// Maps (TrapMetrics, TrapClassification, TrapParameters) → initial TrapDecision.
/// Does not process audio. Transient restore starts at 0 and is calibrated by
/// the mastering engine from measured chain-induced loss.
class TrapAdaptiveEngine {
public:
  [[nodiscard]] Status decide(const TrapMetrics& m, const TrapClassification& c,
                              const TrapParameters& p, TrapDecision& out) const;
};

/// Per-state character scale (open → full, protected states → reduced).
[[nodiscard]] double state_scale(SourceState s, const TrapParameters& p);

}  // namespace stemy::genres::trap
