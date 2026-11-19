#pragma once

#include "stemy/audio/audio_buffer.h"
#include "stemy/core/status.h"
#include "stemy/dsp/audio_safety.h"
#include "stemy/dsp/limiter.h"
#include "stemy/genres/trap/trap_decision.h"

#include <cstdint>
#include <functional>

namespace stemy::genres::trap {

/// Optional diagnostic hook (experiment / tooling only). Null = no taps, identical
/// sonic path. Name is a short stage id (e.g. "07_pre_clipper").
using TrapStageTapFn = std::function<void(const char* name, const audio::AudioBuffer& buffer)>;

struct TrapRenderTelemetry {
  DynamicBandTelemetry dyn808{};
  SubSustainDuckTelemetry sub_sustain_duck{};
  HarmonicsTelemetry harmonics{};
  DynamicBandTelemetry glue{};
  DynamicBandTelemetry presence_cut{};
  DynamicBandTelemetry deess{};
  double kick_boost_max_db = 0.0;
  double snare_boost_max_db = 0.0;
  TrapClipperTelemetry clipper{};
  double pre_limiter_peak_dbfs = -120.0;
  dsp::SafetyReport safety{};  // limiter stats + true-peak safety + output safety
  double input_balance_db = 0.0;
  double output_balance_db = 0.0;
};

/// Trap processing chain:
/// gain → subsonic/mono → 808 dynamics → 808 harmonics → glue → transient restore
/// → presence/air EQ → presence cut → de-ess → mid saturation → clipper
/// → limiter (shared, ISP-aware) → true-peak safety → output safety.
class TrapChain {
public:
  [[nodiscard]] Status prepare(std::uint32_t sample_rate, const TrapDecision& decision);
  [[nodiscard]] Status process(audio::AudioBuffer& buffer, TrapRenderTelemetry& telemetry,
                               const TrapStageTapFn* stage_tap = nullptr);

private:
  TrapDecision d_{};
  std::uint32_t sample_rate_ = 0;
};

}  // namespace stemy::genres::trap
