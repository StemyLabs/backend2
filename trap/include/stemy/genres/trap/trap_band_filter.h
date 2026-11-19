#pragma once

#include "stemy/dsp/biquad.h"

#include <cmath>
#include <cstdint>

namespace stemy::genres::trap {

/// 4th-order Butterworth-ish band extractor (2× HP + 2× LP biquads, Q=0.7071).
/// lo_hz <= 0 → low-pass only; hi_hz <= 0 or >= Nyquist → high-pass only.
class BandFilter {
public:
  void prepare(double sample_rate, double lo_hz, double hi_hz) {
    const double nyq = 0.5 * sample_rate;
    use_hp_ = lo_hz > 0.0 && lo_hz < nyq * 0.98;
    use_lp_ = hi_hz > 0.0 && hi_hz < nyq * 0.98;
    constexpr double kQ = 0.70710678118654752;
    if (use_hp_) {
      const auto c = dsp::BiquadFilter::highpass(sample_rate, lo_hz, kQ);
      hp1_.set_coeffs(c);
      hp2_.set_coeffs(c);
    }
    if (use_lp_) {
      const auto c = dsp::BiquadFilter::lowpass(sample_rate, hi_hz, kQ);
      lp1_.set_coeffs(c);
      lp2_.set_coeffs(c);
    }
    reset();
  }

  void reset() {
    hp1_.reset();
    hp2_.reset();
    lp1_.reset();
    lp2_.reset();
  }

  [[nodiscard]] float process(float x) {
    float y = x;
    if (use_hp_) y = hp2_.process(hp1_.process(y));
    if (use_lp_) y = lp2_.process(lp1_.process(y));
    return y;
  }

private:
  dsp::BiquadFilter hp1_{}, hp2_{}, lp1_{}, lp2_{};
  bool use_hp_ = false;
  bool use_lp_ = false;
};

/// One-pole smoothing coefficient for a time constant in ms.
[[nodiscard]] inline double one_pole_coef(double ms, double sample_rate) {
  if (!(ms > 0.0) || !(sample_rate > 0.0)) return 0.0;
  return std::exp(-1.0 / (0.001 * ms * sample_rate));
}

/// Attack/release envelope follower on a non-negative detector value.
struct EnvelopeFollower {
  double attack = 0.0;
  double release = 0.0;
  double state = 0.0;

  void prepare(double attack_ms, double release_ms, double sample_rate) {
    attack = one_pole_coef(attack_ms, sample_rate);
    release = one_pole_coef(release_ms, sample_rate);
    state = 0.0;
  }
  double process(double x) {
    const double c = (x > state) ? attack : release;
    state = c * state + (1.0 - c) * x;
    return state;
  }
};

}  // namespace stemy::genres::trap
