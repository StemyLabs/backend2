#pragma once

#include "stemy/analysis/analysis_result.h"
#include "stemy/audio/audio_buffer.h"
#include "stemy/audio/audio_format.h"
#include "stemy/core/status.h"
#include "stemy/genres/trap/trap_chain.h"
#include "stemy/genres/trap/trap_classifier.h"
#include "stemy/genres/trap/trap_decision.h"
#include "stemy/genres/trap/trap_gates.h"
#include "stemy/genres/trap/trap_metrics.h"
#include "stemy/genres/trap/trap_parameters.h"

#include <filesystem>
#include <string>
#include <vector>

namespace stemy::genres::trap {

/// One rendered search candidate (excerpt or full-file verification).
struct TrapCandidateLog {
  int index = 0;
  std::string phase;   // calibration | base | search | full_verify
  std::string action;  // what changed vs the previous attempt
  double gain_db = 0.0;
  int clip_level = 0;
  double dyn808_max_gr_db = 0.0;
  double kick_restore_db = 0.0;
  double snare_restore_db = 0.0;
  double lufs = 0.0;
  double true_peak_dbtp = 0.0;
  double psr_db = 0.0;
  double crest400_p10_db = 0.0;
  double near_peak_ratio = 0.0;
  double limiter_max_gr_db = 0.0;
  double limiter_avg_gr_db = 0.0;
  double limiter_p95_gr_db = 0.0;
  double limiter_pct_gt_6db = 0.0;
  double loudness_return_per_db = 0.0;  // vs previous accepted candidate
  TrapDelta delta{};
  bool accepted = false;
  std::vector<std::string> failures;  // "gate(value>limit)"
};

struct TrapMasteringStats {
  analysis::AnalysisResult input_analysis;
  analysis::AnalysisResult output_analysis;
  TrapMetrics input_metrics;
  TrapMetrics output_metrics;
  TrapClassification classification;
  TrapDecision initial_decision;
  TrapDecision final_decision;
  TrapRenderTelemetry telemetry;
  TrapDelta delta;  // full-file input → output
  std::vector<GateResult> final_gate_failures;  // soft failures left after full verify
  std::vector<TrapCandidateLog> candidates;
  std::string stop_reason;
  double excerpt_start_s = 0.0;
  double excerpt_length_s = 0.0;
  double calibration_kick_loss_db = 0.0;
  double calibration_snap_loss_db = 0.0;
  int full_verify_backoffs = 0;
  /// Limiter-only references (protected sources only; valid=false otherwise).
  ProtectedReference reference_excerpt;
  ProtectedReference reference_full;
  std::vector<std::string> notes;
};

/// validate → analyze → Trap metrics → classify → decide → excerpt search
/// → full render → full verification → hard true-peak check.
/// Independent of the Hip-Hop MasteringEngine (shares only generic primitives).
class TrapMasteringEngine {
public:
  [[nodiscard]] Status process_buffer(audio::AudioBuffer& buffer, const audio::AudioFormat& format,
                                      const TrapParameters& params,
                                      TrapMasteringStats& stats) const;

  [[nodiscard]] Status process_file(const std::filesystem::path& input,
                                    const std::filesystem::path& output,
                                    const TrapParameters& params, TrapMasteringStats& stats,
                                    bool write_output = true) const;
};

}  // namespace stemy::genres::trap
