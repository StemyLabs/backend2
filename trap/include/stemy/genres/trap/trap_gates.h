#pragma once

#include "stemy/genres/trap/trap_chain.h"
#include "stemy/genres/trap/trap_classifier.h"
#include "stemy/genres/trap/trap_decision.h"
#include "stemy/genres/trap/trap_metrics.h"
#include "stemy/genres/trap/trap_parameters.h"

#include <string>
#include <vector>

namespace stemy::genres::trap {

/// Stage-specific corrective actions, in the order a gate prefers them.
enum class Remedy {
  ClipperDeeper,
  ClipperShallower,
  KickRestoreUp,
  SnareRestoreUp,
  Dyn808Down,
  KickDuckOff,
  GlueDown,
  HarmonicsDown,
  MidSatDown,
  PresenceLiftDown,
  VocalControlDown,  // lighter presence cut + de-ess (subtractive; costs loudness)
  RaiseGain,
  StopGain,
};

[[nodiscard]] const char* to_string(Remedy r);

struct GateResult {
  std::string gate;
  double value = 0.0;
  double limit = 0.0;
  bool hard = false;  // safety gate: never accepted
  std::vector<Remedy> remedies;
};

/// Limiter-only reference for protected sources (see TrapParameters protected_*).
struct ProtectedReference {
  bool valid = false;
  double lufs = 0.0;
  double crest_db = 0.0;
  double psr_db = 0.0;
  double crest400_p10_db = 0.0;
  double kick_loss_db = 0.0;   // reference vs input
  double snap_loss_db = 0.0;
  double limiter_avg_gr_db = 0.0;
  double limiter_p95_gr_db = 0.0;
  double input_headroom_db = 0.0;  // tp ceiling − input true peak (negative = overs)
  double allowance_lu = 0.0;       // allowed loudness above the reference
};

struct GateContext {
  const TrapMetrics& in;
  const TrapMetrics& out;
  const TrapDelta& delta;
  const TrapRenderTelemetry& tel;
  const TrapClassification& cls;
  const TrapDecision& dec;
  const TrapParameters& p;
  const ProtectedReference* ref = nullptr;  // protected sources only
};

/// Protected = MASTERED_LIMITED, CLIPPED, or lossy bandwidth.
[[nodiscard]] bool is_protected_source(const TrapClassification& c);

/// Allowed loudness above the reference: base allowance plus usable input
/// true-peak headroom beyond the margin (capped by mastered_max_extra_db).
[[nodiscard]] double protected_allowance_lu(double input_true_peak_dbtp, const TrapParameters& p);

/// Name of the protected-source loudness guard (search-level: may raise gain).
inline constexpr const char* kLoudnessGuardGate = "protected_loudness_loss";
/// Protected source pushed louder than its reference allows (re-mastering).
inline constexpr const char* kRemasterGate = "protected_remaster";

/// Returns the failing gates (empty = candidate accepted).
[[nodiscard]] std::vector<GateResult> evaluate_trap_gates(const GateContext& ctx);

/// Applies one stage-level remedy to the decision. Returns false when the
/// remedy has nothing left to change (e.g. clipper already off).
/// RaiseGain / StopGain are search-level and always return false here.
bool apply_remedy(TrapDecision& d, Remedy r, const TrapParameters& p);

}  // namespace stemy::genres::trap
