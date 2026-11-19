#include "stemy/genres/trap/trap_chain.h"

#include "stemy/core/dsp_math.h"
#include "stemy/dsp/eq.h"
#include "stemy/dsp/gain_stage.h"
#include "stemy/dsp/low_end_control.h"
#include "stemy/dsp/true_peak_safety.h"

#include <algorithm>
#include <cmath>

namespace stemy::genres::trap {

Status TrapChain::prepare(std::uint32_t sample_rate, const TrapDecision& decision) {
  if (sample_rate == 0) return Status::Error("TrapChain: invalid sample rate");
  if (auto st = dsp::validate_gain_db(decision.input_gain_db); !st) return st;
  d_ = decision;
  sample_rate_ = sample_rate;
  // Source-referred thresholds → absolute at this candidate's input gain.
  const double g = d_.input_gain_db;
  d_.dyn808.threshold_dbfs += g;
  d_.dyn808.kick_level_gate_dbfs += g;
  d_.sub_sustain_duck.kick_level_gate_dbfs += g;
  d_.presence_cut.threshold_dbfs += g;
  d_.deess.threshold_dbfs += g;
  d_.glue.threshold_dbfs += g;
  return Status::Ok();
}

Status TrapChain::process(audio::AudioBuffer& buffer, TrapRenderTelemetry& tel,
                          const TrapStageTapFn* stage_tap) {
  tel = {};
  if (buffer.channel_count() != 2) return Status::Error("TrapChain requires stereo buffer");
  if (sample_rate_ == 0) return Status::Error("TrapChain: not prepared");
  const std::uint32_t sr = sample_rate_;
  auto tap = [&](const char* name) {
    if (stage_tap) (*stage_tap)(name, buffer);
  };
  tel.input_balance_db = dsp::measure_channel_balance_db(buffer);
  tap("00_input");

  dsp::GainStage gain;
  if (auto st = gain.prepare({true, d_.input_gain_db}); !st) return st;
  if (auto st = gain.process(buffer); !st) return st;
  tap("01_after_gain");

  dsp::LowEndControl low;
  if (auto st = low.prepare(sr, d_.low_end); !st) return st;
  if (auto st = low.process(buffer); !st) return st;
  tap("02_after_lowend");

  TrapDynamicBand dyn808;
  if (auto st = dyn808.prepare(sr, d_.dyn808); !st) return st;
  if (auto st = dyn808.process(buffer); !st) return st;
  tel.dyn808 = dyn808.telemetry();
  tap("03_after_dyn808");

  TrapSubSustainDuck sub_duck;
  if (auto st = sub_duck.prepare(sr, d_.sub_sustain_duck); !st) return st;
  if (auto st = sub_duck.process(buffer); !st) return st;
  tel.sub_sustain_duck = sub_duck.telemetry();
  tap("03b_after_sub_sustain_duck");

  TrapHarmonics harm;
  if (auto st = harm.prepare(sr, d_.harmonics); !st) return st;
  if (auto st = harm.process(buffer); !st) return st;
  tel.harmonics = harm.telemetry();
  tap("04_after_harmonics");

  TrapGlue glue;
  if (auto st = glue.prepare(sr, d_.glue); !st) return st;
  if (auto st = glue.process(buffer); !st) return st;
  tel.glue = glue.telemetry();
  tap("05_after_glue");

  TrapTransientRestore trans;
  if (auto st = trans.prepare(sr, d_.transient); !st) return st;
  if (auto st = trans.process(buffer); !st) return st;
  tel.kick_boost_max_db = trans.max_kick_boost_db();
  tel.snare_boost_max_db = trans.max_snare_boost_db();
  tap("06_after_transient");

  const bool any_tone = std::any_of(d_.tone_eq.bands.begin(), d_.tone_eq.bands.end(),
                                    [](const dsp::EqBandParams& b) { return b.enabled; });
  if (any_tone) {
    dsp::Eq tone;
    if (auto st = tone.prepare(sr, d_.tone_eq); !st) return st;
    if (auto st = tone.process(buffer); !st) return st;
  }
  tap("06b_after_tone");

  TrapDynamicBand pres;
  if (auto st = pres.prepare(sr, d_.presence_cut); !st) return st;
  if (auto st = pres.process(buffer); !st) return st;
  tel.presence_cut = pres.telemetry();

  TrapDynamicBand deess;
  if (auto st = deess.prepare(sr, d_.deess); !st) return st;
  if (auto st = deess.process(buffer); !st) return st;
  tel.deess = deess.telemetry();

  TrapMidSaturation sat;
  if (auto st = sat.prepare(sr, d_.midsat); !st) return st;
  if (auto st = sat.process(buffer); !st) return st;
  tap("07_pre_clipper");

  TrapClipper clip;
  if (auto st = clip.prepare(sr, d_.clipper); !st) return st;
  if (auto st = clip.process(buffer); !st) return st;
  tel.clipper = clip.telemetry();
  tel.pre_limiter_peak_dbfs = tel.clipper.peak_after_dbfs;
  tap("08_post_clipper");

  dsp::Limiter lim;
  if (auto st = lim.prepare(sr, d_.limiter); !st) return st;
  if (auto st = lim.process(buffer); !st) return st;
  {
    const auto& t = lim.telemetry();
    auto& s = tel.safety;
    s.limiter_max_gr_db = t.max_gr_db;
    s.limiter_avg_gr_while_active_db = t.avg_gr_while_active_db;
    s.limiter_p95_gr_while_active_db = t.p95_gr_while_active_db;
    s.limiter_pct_time_gr_gt_1db = t.pct_time_gr_gt_1db;
    s.limiter_pct_time_gr_gt_3db = t.pct_time_gr_gt_3db;
    s.limiter_pct_time_gr_gt_6db = t.pct_time_gr_gt_6db;
    s.limiter_pct_time_active =
        t.frames_total ? 100.0f * static_cast<float>(t.frames_active) /
                             static_cast<float>(t.frames_total)
                       : 0.0f;
    s.limiter_true_peak_aware = t.true_peak_aware;
    s.limiter_max_detected_peak_linear = t.max_detected_peak_linear;
  }
  tap("09_post_limiter");

  dsp::TruePeakSafety tps;
  dsp::TruePeakSafetyParams tpp;
  tpp.enabled = true;
  tpp.ceiling_dbtp = d_.tp_ceiling_dbtp;
  tpp.oversample_factor = 4;
  if (auto st = tps.prepare(tpp); !st) return st;
  if (auto st = tps.process(buffer, tel.safety); !st) return st;
  if (auto st = dsp::apply_output_safety(buffer, tel.safety); !st) return st;
  tel.output_balance_db = tel.safety.channel_balance_db.value_or(0.0);
  tap("10_final");
  return Status::Ok();
}

}  // namespace stemy::genres::trap
