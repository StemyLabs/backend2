#pragma once

#include "stemy/genres/trap/trap_metrics.h"
#include "stemy/genres/trap/trap_parameters.h"

#include <string>
#include <vector>

namespace stemy::genres::trap {

enum class SourceState { OpenPremaster, HotPremaster, MasteredLimited, Clipped, Other };
enum class Band808 { DeepSub, Mid808, Split };
enum class LowSustain { Sustained, Mixed, Rhythmic };
enum class VocalTone { Dark, Neutral, Bright };

[[nodiscard]] const char* to_string(SourceState s);
[[nodiscard]] const char* to_string(Band808 b);
[[nodiscard]] const char* to_string(LowSustain s);
[[nodiscard]] const char* to_string(VocalTone t);

/// Measurable-property classification. No filename or song knowledge.
struct TrapClassification {
  SourceState state = SourceState::Other;
  Band808 band_808 = Band808::Split;
  LowSustain sustain = LowSustain::Mixed;
  VocalTone vocal_tone = VocalTone::Neutral;
  bool lossy = false;
  double usable_bandwidth_hz = 0.0;  // detected cutoff, or Nyquist when not lossy
  bool kick_808_overlap_high = false;
  bool wide_low_end = false;
  double deep_sub_fraction = 0.0;    // (20–45) / (20–70)
  std::vector<std::string> reasons;
};

[[nodiscard]] TrapClassification classify_trap_source(const TrapMetrics& m,
                                                      const TrapParameters& p);

}  // namespace stemy::genres::trap
