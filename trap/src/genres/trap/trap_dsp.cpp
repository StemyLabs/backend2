#include "stemy/genres/trap/trap_dsp.h"

#include "stemy/core/dsp_math.h"
#include "stemy/dsp/saturation.h"
#include "stemy/dsp/soft_peak_rounder.h"
#include "stemy/genres/trap/trap_band_filter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace stemy::genres::trap {
namespace {

constexpr double kEps = 1e-20;

bool finite_all(std::initializer_list<double> v) {
  for (double x : v) {
    if (!std::isfinite(x)) return false;
  }
  return true;
}

Status check_stereo(const audio::AudioBuffer& b, const char* who) {
  if (b.channel_count() != 2) return Status::Error(std::string(who) + ": stereo required");
  return Status::Ok();
}

Status check_band(double sr, double lo, double hi, const char* who) {
  if (!finite_all({lo, hi}) || lo < 0.0 || hi <= lo || hi >= 0.5 * sr) {
    return Status::Error(std::string(who) + ": invalid band");
  }
  return Status::Ok();
}

double power_db(double p) { return 10.0 * std::log10(std::max(p, kEps)); }

/// Onset strength (dB) = fast vs slow mean-power envelope, minus a dead zone.
/// Both envelopes are symmetric one-poles on x², so steady signals settle at
/// equal levels (strength ≤ 0) and only rising energy registers.
struct OnsetDetector {
  double fast_c = 0.0, slow_c = 0.0, fast = 0.0, slow = 0.0;
  static constexpr double kDeadZoneDb = 2.0;
  void prepare(double sr, double fast_ms) {
    fast_c = one_pole_coef(fast_ms, sr);
    slow_c = one_pole_coef(60.0, sr);
    fast = slow = 0.0;
  }
  double process(double x) {
    const double e2 = x * x;
    fast = fast_c * fast + (1.0 - fast_c) * e2;
    slow = slow_c * slow + (1.0 - slow_c) * e2;
    return power_db(fast) - power_db(slow) - kDeadZoneDb;
  }
};

}  // namespace

// ---------------------------------------------------------------------------
Status TrapDynamicBand::prepare(std::uint32_t sample_rate, const DynamicBandParams& params) {
  sr_ = static_cast<double>(sample_rate);
  if (sample_rate == 0) return Status::Error("TrapDynamicBand: invalid sample rate");
  if (params.enabled) {
    if (auto st = check_band(sr_, params.lo_hz, params.hi_hz, "TrapDynamicBand"); !st) return st;
    if (!finite_all({params.threshold_dbfs, params.ratio, params.attack_ms, params.release_ms,
                     params.max_gr_db, params.kick_duck_db}) ||
        params.ratio < 1.0 || params.ratio > 20.0 || params.attack_ms <= 0.0 ||
        params.release_ms <= 0.0 || params.max_gr_db < 0.0 || params.max_gr_db > 12.0 ||
        params.kick_duck_db < 0.0 || params.kick_duck_db > 6.0) {
      return Status::Error("TrapDynamicBand: parameter out of range");
    }
    if (params.kick_duck_enabled) {
      if (auto st = check_band(sr_, params.kick_lo_hz, params.kick_hi_hz, "TrapDynamicBand kick");
          !st) {
        return st;
      }
    }
  }
  p_ = params;
  tel_ = {};
  return Status::Ok();
}

Status TrapDynamicBand::process(audio::AudioBuffer& buffer) {
  tel_ = {};
  if (auto st = check_stereo(buffer, "TrapDynamicBand"); !st) return st;
  if (!p_.enabled || (p_.max_gr_db <= 0.0 && (!p_.kick_duck_enabled || p_.kick_duck_db <= 0.0))) {
    return Status::Ok();
  }
  BandFilter det, bl, br, kick;
  det.prepare(sr_, p_.lo_hz, p_.hi_hz);
  bl.prepare(sr_, p_.lo_hz, p_.hi_hz);
  br.prepare(sr_, p_.lo_hz, p_.hi_hz);
  kick.prepare(sr_, p_.kick_lo_hz, p_.kick_hi_hz);
  EnvelopeFollower env;
  env.prepare(p_.attack_ms, p_.release_ms, sr_);
  // Kick duck key: kick-band onset, gated by kick-band level so the 808's own
  // attack (leaking into the kick band at a much lower level) cannot duck itself.
  OnsetDetector kick_onset;
  kick_onset.prepare(sr_, 5.0);
  EnvelopeFollower duck;
  duck.prepare(2.0, 60.0, sr_);
  const double slope = 1.0 - 1.0 / p_.ratio;
  const bool use_duck = p_.kick_duck_enabled && p_.kick_duck_db > 0.0;

  // Pass 1 (auto makeup): energy-weighted mean gain of the band after control, so
  // the band's total energy is preserved while its peaks/sustain are levelled.
  double makeup_db = 0.0;
  if (p_.auto_makeup && p_.max_gr_db > 0.0) {
    BandFilter det1;
    det1.prepare(sr_, p_.lo_hz, p_.hi_hz);
    EnvelopeFollower env1;
    env1.prepare(p_.attack_ms, p_.release_ms, sr_);
    double w_sum = 0.0, wg_sum = 0.0;
    for (std::size_t i = 0; i < buffer.frame_count(); ++i) {
      const double m = 0.5 * (static_cast<double>(buffer.at(i, 0)) + buffer.at(i, 1));
      const double d = det1.process(static_cast<float>(m));
      const double level = power_db(env1.process(d * d));
      const double gr = std::min(p_.max_gr_db, std::max(0.0, (level - p_.threshold_dbfs) * slope));
      w_sum += d * d;
      wg_sum += d * d * std::pow(10.0, -gr / 10.0);
    }
    if (w_sum > 0.0 && wg_sum > 0.0) {
      makeup_db = std::clamp(-10.0 * std::log10(wg_sum / w_sum), 0.0, p_.max_gr_db);
    }
  }
  tel_.makeup_db = makeup_db;

  double gr_sum = 0.0;
  std::size_t active = 0;
  const std::size_t n = buffer.frame_count();
  for (std::size_t i = 0; i < n; ++i) {
    const float l = buffer.at(i, 0), r = buffer.at(i, 1);
    const double m = 0.5 * (static_cast<double>(l) + r);
    const double d = det.process(static_cast<float>(m));
    const double level = power_db(env.process(d * d));
    double gr = std::min(p_.max_gr_db, std::max(0.0, (level - p_.threshold_dbfs) * slope));
    if (use_duck) {
      const double k = kick.process(static_cast<float>(m));
      const double onset = kick_onset.process(k);
      const bool loud_enough = power_db(kick_onset.fast) >= p_.kick_level_gate_dbfs;
      const double strength = loud_enough ? onset - p_.kick_sensitivity_db : 0.0;
      const double target = p_.kick_duck_db * std::clamp(strength / 3.0, 0.0, 1.0);
      const double dk = duck.process(target);
      tel_.max_duck_db = std::max(tel_.max_duck_db, dk);
      gr += dk;
    }
    const float g = static_cast<float>(db_to_linear(makeup_db - gr));
    const float bl_s = bl.process(l), br_s = br.process(r);
    buffer.at(i, 0) = l + (g - 1.0f) * bl_s;
    buffer.at(i, 1) = r + (g - 1.0f) * br_s;
    tel_.max_gr_db = std::max(tel_.max_gr_db, gr);
    if (gr > 0.1) {
      gr_sum += gr;
      ++active;
    }
  }
  tel_.avg_gr_active_db = active ? gr_sum / static_cast<double>(active) : 0.0;
  tel_.pct_active = n ? 100.0 * static_cast<double>(active) / static_cast<double>(n) : 0.0;
  return Status::Ok();
}

// ---------------------------------------------------------------------------
Status TrapSubSustainDuck::prepare(std::uint32_t sample_rate, const SubSustainDuckParams& params) {
  sr_ = static_cast<double>(sample_rate);
  if (sample_rate == 0) return Status::Error("TrapSubSustainDuck: invalid sample rate");
  if (params.enabled) {
    if (auto st = check_band(sr_, params.lo_hz, params.hi_hz, "TrapSubSustainDuck"); !st) return st;
    if (auto st = check_band(sr_, params.kick_lo_hz, params.kick_hi_hz, "TrapSubSustainDuck kick");
        !st) {
      return st;
    }
    if (!finite_all({params.duck_db, params.lookahead_ms, params.attack_ms, params.release_ms,
                     params.kick_sensitivity_db, params.kick_level_gate_dbfs}) ||
        params.duck_db < 0.0 || params.duck_db > 8.0 || params.lookahead_ms < 0.0 ||
        params.lookahead_ms > 20.0 || params.attack_ms <= 0.0 || params.attack_ms > 50.0 ||
        params.release_ms <= 0.0 || params.release_ms > 500.0) {
      return Status::Error("TrapSubSustainDuck: parameter out of range");
    }
  }
  p_ = params;
  tel_ = {};
  return Status::Ok();
}

Status TrapSubSustainDuck::process(audio::AudioBuffer& buffer) {
  tel_ = {};
  if (auto st = check_stereo(buffer, "TrapSubSustainDuck"); !st) return st;
  if (!p_.enabled || p_.duck_db <= 0.0) return Status::Ok();

  const std::size_t n = buffer.frame_count();
  const long look = std::max(0L, std::lround(p_.lookahead_ms * 0.001 * sr_));

  // Sidechain on undelayed mid: kick-band onset → duck target envelope.
  BandFilter kick_f;
  kick_f.prepare(sr_, p_.kick_lo_hz, p_.kick_hi_hz);
  OnsetDetector onset;
  onset.prepare(sr_, 5.0);
  EnvelopeFollower duck_env;
  duck_env.prepare(p_.attack_ms, p_.release_ms, sr_);
  std::vector<float> duck_db(n, 0.0f);
  for (std::size_t i = 0; i < n; ++i) {
    const double m =
        0.5 * (static_cast<double>(buffer.at(i, 0)) + static_cast<double>(buffer.at(i, 1)));
    const double k = kick_f.process(static_cast<float>(m));
    const double strength_raw = onset.process(k);
    const bool loud_enough = power_db(onset.fast) >= p_.kick_level_gate_dbfs;
    const double strength = loud_enough ? strength_raw - p_.kick_sensitivity_db : 0.0;
    const double target = p_.duck_db * std::clamp(strength / 3.0, 0.0, 1.0);
    duck_db[i] = static_cast<float>(duck_env.process(target));
  }

  // Apply duck to delayed audio so reduction leads the tip (lookahead).
  BandFilter bl, br;
  bl.prepare(sr_, p_.lo_hz, p_.hi_hz);
  br.prepare(sr_, p_.lo_hz, p_.hi_hz);
  double duck_sum = 0.0;
  std::size_t active = 0;
  for (std::size_t i = 0; i < n; ++i) {
    const std::size_t si = static_cast<std::size_t>(
        std::min(static_cast<long>(n) - 1, static_cast<long>(i) + look));
    const float ddb = duck_db[si];
    const float g = static_cast<float>(db_to_linear(-static_cast<double>(ddb)));
    const float l = buffer.at(i, 0), r = buffer.at(i, 1);
    const float bl_s = bl.process(l), br_s = br.process(r);
    buffer.at(i, 0) = l + (g - 1.0f) * bl_s;
    buffer.at(i, 1) = r + (g - 1.0f) * br_s;
    tel_.max_duck_db = std::max(tel_.max_duck_db, static_cast<double>(ddb));
    if (ddb > 0.1f) {
      duck_sum += ddb;
      ++active;
    }
  }
  tel_.avg_duck_active_db = active ? duck_sum / static_cast<double>(active) : 0.0;
  tel_.pct_active = n ? 100.0 * static_cast<double>(active) / static_cast<double>(n) : 0.0;
  return Status::Ok();
}

// ---------------------------------------------------------------------------
Status TrapHarmonics::prepare(std::uint32_t sample_rate, const HarmonicsParams& params) {
  sr_ = static_cast<double>(sample_rate);
  if (sample_rate == 0) return Status::Error("TrapHarmonics: invalid sample rate");
  if (params.enabled) {
    if (auto st = check_band(sr_, params.src_lo_hz, params.src_hi_hz, "TrapHarmonics src"); !st) {
      return st;
    }
    if (auto st = check_band(sr_, params.out_hp_hz, params.out_lp_hz, "TrapHarmonics out"); !st) {
      return st;
    }
    if (!finite_all({params.amount, params.weight_2nd, params.weight_3rd}) ||
        params.amount < 0.0 || params.amount > 0.5 || params.weight_2nd < 0.0 ||
        params.weight_3rd < 0.0 || params.weight_2nd + params.weight_3rd > 1.0 + 1e-9) {
      return Status::Error("TrapHarmonics: parameter out of range");
    }
  }
  p_ = params;
  tel_ = {};
  return Status::Ok();
}

Status TrapHarmonics::process(audio::AudioBuffer& buffer) {
  tel_ = {};
  if (auto st = check_stereo(buffer, "TrapHarmonics"); !st) return st;
  if (!p_.enabled || p_.amount <= 0.0) return Status::Ok();
  BandFilter src, out;
  src.prepare(sr_, p_.src_lo_hz, p_.src_hi_hz);
  out.prepare(sr_, p_.out_hp_hz, p_.out_lp_hz);
  EnvelopeFollower env;
  env.prepare(5.0, 150.0, sr_);
  const float amt = static_cast<float>(p_.amount);
  double add_sq = 0.0, mid_sq = 0.0;
  for (std::size_t i = 0; i < buffer.frame_count(); ++i) {
    const float l = buffer.at(i, 0), r = buffer.at(i, 1);
    const double m = 0.5 * (static_cast<double>(l) + r);
    const double b = src.process(static_cast<float>(m));
    const double e = env.process(std::fabs(b));
    const double u = std::clamp(b / std::max(e, 1e-9), -1.0, 1.0);
    const double t2 = 2.0 * u * u - 1.0;
    const double t3 = 4.0 * u * u * u - 3.0 * u;
    const double h = e * (p_.weight_2nd * t2 + p_.weight_3rd * t3);
    const float add = amt * out.process(static_cast<float>(h));
    buffer.at(i, 0) = l + add;
    buffer.at(i, 1) = r + add;
    add_sq += static_cast<double>(add) * add;
    mid_sq += m * m;
  }
  tel_.added_rms_rel_db = power_db(add_sq) - power_db(mid_sq);
  return Status::Ok();
}

// ---------------------------------------------------------------------------
Status TrapTransientRestore::prepare(std::uint32_t sample_rate,
                                     const TransientRestoreParams& params) {
  sr_ = static_cast<double>(sample_rate);
  if (sample_rate == 0) return Status::Error("TrapTransientRestore: invalid sample rate");
  if (params.enabled) {
    if (!finite_all({params.kick_restore_db, params.snare_restore_db, params.sensitivity_db}) ||
        params.kick_restore_db < 0.0 || params.kick_restore_db > 6.0 ||
        params.snare_restore_db < 0.0 || params.snare_restore_db > 6.0 ||
        params.sensitivity_db <= 0.0) {
      return Status::Error("TrapTransientRestore: parameter out of range");
    }
    if (auto st = check_band(sr_, params.kick_lo_hz, params.kick_hi_hz, "TrapTransientRestore");
        !st) {
      return st;
    }
    const double snare_hi = std::min(params.snare_hi_hz, 0.45 * sr_);
    if (auto st = check_band(sr_, params.snare_lo_hz, snare_hi, "TrapTransientRestore"); !st) {
      return st;
    }
  }
  p_ = params;
  return Status::Ok();
}

void TrapTransientRestore::process_band(audio::AudioBuffer& buffer, double lo, double hi,
                                        double restore_db, double& max_boost) {
  BandFilter det, bl, br;
  det.prepare(sr_, lo, hi);
  bl.prepare(sr_, lo, hi);
  br.prepare(sr_, lo, hi);
  OnsetDetector onset;
  onset.prepare(sr_, lo < 500.0 ? 5.0 : 1.0);  // low band needs more ripple smoothing
  EnvelopeFollower smooth;
  smooth.prepare(1.0, 40.0, sr_);
  for (std::size_t i = 0; i < buffer.frame_count(); ++i) {
    const float l = buffer.at(i, 0), r = buffer.at(i, 1);
    const double m = 0.5 * (static_cast<double>(l) + r);
    const double strength = onset.process(det.process(static_cast<float>(m)));
    const double target = restore_db * std::clamp(strength / p_.sensitivity_db, 0.0, 1.0);
    const double boost = smooth.process(target);
    max_boost = std::max(max_boost, boost);
    const float g = static_cast<float>(db_to_linear(boost));
    buffer.at(i, 0) = l + (g - 1.0f) * bl.process(l);
    buffer.at(i, 1) = r + (g - 1.0f) * br.process(r);
  }
}

Status TrapTransientRestore::process(audio::AudioBuffer& buffer) {
  max_kick_ = max_snare_ = 0.0;
  if (auto st = check_stereo(buffer, "TrapTransientRestore"); !st) return st;
  if (!p_.enabled) return Status::Ok();
  if (p_.kick_restore_db > 0.0) {
    process_band(buffer, p_.kick_lo_hz, p_.kick_hi_hz, p_.kick_restore_db, max_kick_);
  }
  if (p_.snare_restore_db > 0.0) {
    process_band(buffer, p_.snare_lo_hz, std::min(p_.snare_hi_hz, 0.45 * sr_),
                 p_.snare_restore_db, max_snare_);
  }
  return Status::Ok();
}

// ---------------------------------------------------------------------------
Status TrapGlue::prepare(std::uint32_t sample_rate, const GlueParams& params) {
  sr_ = static_cast<double>(sample_rate);
  if (sample_rate == 0) return Status::Error("TrapGlue: invalid sample rate");
  if (params.enabled &&
      (!finite_all({params.threshold_dbfs, params.ratio, params.attack_ms, params.release_ms,
                    params.knee_db, params.max_gr_db, params.sidechain_hpf_hz}) ||
       params.ratio < 1.0 || params.ratio > 10.0 || params.attack_ms <= 0.0 ||
       params.release_ms <= 0.0 || params.knee_db < 0.0 || params.max_gr_db < 0.0 ||
       params.max_gr_db > 12.0 || params.sidechain_hpf_hz <= 0.0 ||
       params.sidechain_hpf_hz >= 0.45 * sr_)) {
    return Status::Error("TrapGlue: parameter out of range");
  }
  p_ = params;
  tel_ = {};
  return Status::Ok();
}

Status TrapGlue::process(audio::AudioBuffer& buffer) {
  tel_ = {};
  if (auto st = check_stereo(buffer, "TrapGlue"); !st) return st;
  if (!p_.enabled || p_.ratio <= 1.0 || p_.max_gr_db <= 0.0) return Status::Ok();
  BandFilter sc;
  sc.prepare(sr_, p_.sidechain_hpf_hz, 0.0);
  EnvelopeFollower env;
  env.prepare(p_.attack_ms, p_.release_ms, sr_);
  const double slope = 1.0 - 1.0 / p_.ratio;
  const double half_knee = 0.5 * p_.knee_db;
  double gr_sum = 0.0;
  std::size_t active = 0;
  const std::size_t n = buffer.frame_count();
  for (std::size_t i = 0; i < n; ++i) {
    const float l = buffer.at(i, 0), r = buffer.at(i, 1);
    const double s = sc.process(static_cast<float>(0.5 * (static_cast<double>(l) + r)));
    const double over = power_db(env.process(s * s)) - p_.threshold_dbfs;
    double gr = 0.0;
    if (over >= half_knee) {
      gr = over * slope;
    } else if (over > -half_knee && p_.knee_db > 0.0) {
      const double x = over + half_knee;
      gr = slope * x * x / (2.0 * p_.knee_db);
    }
    gr = std::min(gr, p_.max_gr_db);
    const float g = static_cast<float>(db_to_linear(-gr));
    buffer.at(i, 0) = l * g;
    buffer.at(i, 1) = r * g;
    tel_.max_gr_db = std::max(tel_.max_gr_db, gr);
    if (gr > 0.1) {
      gr_sum += gr;
      ++active;
    }
  }
  tel_.avg_gr_active_db = active ? gr_sum / static_cast<double>(active) : 0.0;
  tel_.pct_active = n ? 100.0 * static_cast<double>(active) / static_cast<double>(n) : 0.0;
  return Status::Ok();
}

// ---------------------------------------------------------------------------
Status TrapMidSaturation::prepare(std::uint32_t sample_rate, const MidSaturationParams& params) {
  sr_ = static_cast<double>(sample_rate);
  if (sample_rate == 0) return Status::Error("TrapMidSaturation: invalid sample rate");
  if (params.enabled) {
    if (auto st = check_band(sr_, params.lo_hz, params.hi_hz, "TrapMidSaturation"); !st) return st;
    if (!finite_all({params.drive, params.mix, params.protect_hz}) || params.drive < 0.0 ||
        params.drive > 10.0 || params.mix < 0.0 || params.mix > 1.0 ||
        params.protect_hz <= params.lo_hz || params.protect_hz >= 0.5 * sr_) {
      return Status::Error("TrapMidSaturation: parameter out of range");
    }
  }
  p_ = params;
  return Status::Ok();
}

Status TrapMidSaturation::process(audio::AudioBuffer& buffer) {
  if (auto st = check_stereo(buffer, "TrapMidSaturation"); !st) return st;
  if (!p_.enabled || p_.mix <= 0.0 || p_.drive <= 0.0) return Status::Ok();
  const std::size_t n = buffer.frame_count();
  audio::AudioBuffer band(n, 2);
  BandFilter f[2];
  for (int c = 0; c < 2; ++c) f[c].prepare(sr_, p_.lo_hz, p_.hi_hz);
  for (std::size_t i = 0; i < n; ++i) {
    for (std::uint16_t c = 0; c < 2; ++c) band.at(i, c) = f[c].process(buffer.at(i, c));
  }
  audio::AudioBuffer sat = band;
  dsp::SaturationParams sp;
  sp.enabled = true;
  sp.drive = p_.drive;
  sp.mix = 1.0;
  sp.oversample_factor = 1;  // band is ≤ hi_hz and the delta is low-passed below
  sp.preserve_gain = true;
  dsp::Saturation s;
  if (auto st = s.prepare(sp); !st) return st;
  if (auto st = s.process(sat); !st) return st;
  BandFilter protect[2];
  for (int c = 0; c < 2; ++c) protect[c].prepare(sr_, 0.0, p_.protect_hz);
  const float mix = static_cast<float>(p_.mix);
  for (std::size_t i = 0; i < n; ++i) {
    for (std::uint16_t c = 0; c < 2; ++c) {
      const float delta = protect[c].process(sat.at(i, c) - band.at(i, c));
      buffer.at(i, c) += mix * delta;
    }
  }
  return Status::Ok();
}

// ---------------------------------------------------------------------------
namespace {

constexpr int kIspTaps = 12;  // per side
constexpr int kIspPhases = 3; // fractional positions 1/4, 2/4, 3/4

/// Kaiser-windowed (β = 8) sinc interpolation kernels for 4× reconstruction.
const std::array<std::array<double, 2 * kIspTaps>, kIspPhases>& isp_kernels() {
  static const auto k = [] {
    std::array<std::array<double, 2 * kIspTaps>, kIspPhases> h{};
    auto bessel_i0 = [](double x) {
      double sum = 1.0, term = 1.0;
      for (int m = 1; m < 30; ++m) {
        term *= (x / (2.0 * m)) * (x / (2.0 * m));
        sum += term;
      }
      return sum;
    };
    constexpr double kBeta = 8.0, kPiL = 3.14159265358979323846;
    for (int ph = 0; ph < kIspPhases; ++ph) {
      const double frac = (ph + 1) / 4.0;
      for (int k2 = 0; k2 < 2 * kIspTaps; ++k2) {
        const double t = (k2 - (kIspTaps - 1)) - frac;  // sample offset − position
        const double sinc = std::fabs(t) < 1e-12 ? 1.0 : std::sin(kPiL * t) / (kPiL * t);
        const double r = t / (kIspTaps + 0.5);
        const double w = std::fabs(r) < 1.0 ? bessel_i0(kBeta * std::sqrt(1.0 - r * r)) /
                                                   bessel_i0(kBeta)
                                             : 0.0;
        h[ph][k2] = sinc * w;
      }
    }
    return h;
  }();
  return k;
}

}  // namespace

std::vector<float> reconstructed_peaks(const audio::AudioBuffer& b) {
  const auto& h = isp_kernels();
  const std::size_t n = b.frame_count();
  std::vector<float> pk(n, 0.0f);
  for (std::uint16_t c = 0; c < b.channel_count(); ++c) {
    for (std::size_t i = 0; i < n; ++i) {
      pk[i] = std::max(pk[i], std::fabs(b.at(i, c)));
      if (i + 1 >= n) continue;
      for (int ph = 0; ph < kIspPhases; ++ph) {
        double acc = 0.0;
        for (int k2 = 0; k2 < 2 * kIspTaps; ++k2) {
          const long j = static_cast<long>(i) + k2 - (kIspTaps - 1);
          if (j < 0 || j >= static_cast<long>(n)) continue;
          acc += h[ph][k2] * b.at(static_cast<std::size_t>(j), c);
        }
        const float a = static_cast<float>(std::fabs(acc));
        pk[i] = std::max(pk[i], a);
        pk[i + 1] = std::max(pk[i + 1], a);
      }
    }
  }
  return pk;
}

Status TrapClipper::prepare(std::uint32_t sample_rate, const TrapClipperParams& params) {
  sr_ = static_cast<double>(sample_rate);
  if (params.enabled && params.true_peak_aware &&
      (sample_rate == 0 || !std::isfinite(params.tp_window_ms) || params.tp_window_ms < 0.05 ||
       params.tp_window_ms > 5.0)) {
    return Status::Error("TrapClipper: invalid true-peak window / sample rate");
  }
  if (params.enabled && params.true_peak_aware && params.tp_lf_hold) {
    const double nyq = 0.5 * static_cast<double>(sample_rate);
    if (!std::isfinite(params.tp_split_hz) || params.tp_split_hz < 80.0 ||
        params.tp_split_hz > std::min(800.0, nyq * 0.45)) {
      return Status::Error("TrapClipper: invalid tp_split_hz for LF TP-hold");
    }
  }
  if (params.enabled && params.true_peak_aware && params.tp_kick_freeze) {
    if (!std::isfinite(params.tp_kick_freeze_ms) || params.tp_kick_freeze_ms < 4.0 ||
        params.tp_kick_freeze_ms > 40.0 || !std::isfinite(params.tp_kick_freeze_amount) ||
        params.tp_kick_freeze_amount < 0.0 || params.tp_kick_freeze_amount > 1.0) {
      return Status::Error("TrapClipper: invalid tp_kick_freeze parameters");
    }
  }
  if (params.enabled && params.true_peak_aware && params.tp_asym_hold) {
    if (!std::isfinite(params.tp_asym_pre_ms) || params.tp_asym_pre_ms < 0.0 ||
        params.tp_asym_pre_ms > params.tp_window_ms) {
      return Status::Error("TrapClipper: invalid tp_asym_pre_ms");
    }
  }
  if (params.enabled) {
    dsp::SoftPeakRoundParams sp;
    sp.enabled = true;
    sp.ceiling_dbfs = params.ceiling_dbfs;
    sp.drive = params.drive;
    sp.oversample_factor = params.oversample_factor;
    dsp::SoftPeakRounder probe;
    if (auto st = probe.prepare(sp); !st) return st;
  }
  p_ = params;
  tel_ = {};
  return Status::Ok();
}

Status TrapClipper::process(audio::AudioBuffer& buffer) {
  tel_ = {};
  if (auto st = check_stereo(buffer, "TrapClipper"); !st) return st;
  double pk = 0.0;
  for (std::size_t i = 0; i < buffer.sample_count(); ++i) {
    pk = std::max(pk, static_cast<double>(std::fabs(buffer.data()[i])));
  }
  tel_.peak_before_dbfs = linear_to_db(pk);
  tel_.peak_after_dbfs = tel_.peak_before_dbfs;
  if (!p_.enabled) return Status::Ok();
  if (pk <= db_to_linear(p_.ceiling_dbfs)) {
    return p_.true_peak_aware ? hold_true_peak(buffer) : Status::Ok();
  }

  dsp::SoftPeakRoundParams sp;
  sp.enabled = true;
  sp.ceiling_dbfs = p_.ceiling_dbfs;
  sp.drive = p_.drive;
  sp.oversample_factor = p_.oversample_factor;
  dsp::SoftPeakRounder shaped;
  if (auto st = shaped.prepare(sp); !st) return st;
  audio::AudioBuffer wet = buffer;
  if (auto st = shaped.process(wet); !st) return st;

  audio::AudioBuffer ref = buffer;
  if (p_.oversample_factor > 1) {
    // Same linear resampling path with a ceiling that never engages: isolates
    // the rounder's interpolation filter so it cancels in (wet − ref).
    sp.ceiling_dbfs = 12.0;
    dsp::SoftPeakRounder filter_only;
    if (auto st = filter_only.prepare(sp); !st) return st;
    if (auto st = filter_only.process(ref); !st) return st;
  }
  std::size_t shaped_count = 0;
  double pk_after = 0.0;
  for (std::size_t i = 0; i < buffer.sample_count(); ++i) {
    const float delta = wet.data()[i] - ref.data()[i];
    if (std::fabs(delta) > 1e-7f) ++shaped_count;
    buffer.data()[i] += delta;
    pk_after = std::max(pk_after, static_cast<double>(std::fabs(buffer.data()[i])));
  }
  tel_.peak_after_dbfs = linear_to_db(pk_after);
  tel_.pct_samples_shaped =
      100.0 * static_cast<double>(shaped_count) / static_cast<double>(buffer.sample_count());
  if (p_.true_peak_aware) return hold_true_peak(buffer);
  return Status::Ok();
}

Status TrapClipper::hold_true_peak(audio::AudioBuffer& buffer) {
  // Windowed gain: g_req = target / reconstructed peak; min over a window; then
  // a moving average (never exceeds g_req at any sample).
  // Default: symmetric ±W min + ±W/2 MA, apply g to both channels.
  // Experimental tp_lf_hold: apply g only to an LR4 low band; HF unducked.
  // Experimental tp_kick_freeze: after computing g, latch toward unity for
  // freeze_ms after a kick-band onset (broadband apply; disables lf_only).
  // Experimental tp_asym_hold: asymmetric min [i−W_pre, i+W_post] with
  // W_pre ≪ W_post so the attack ramp is less ducked (ignored if freeze on).
  // Iterated because the gain itself changes reconstruction slightly.
  const float target = static_cast<float>(db_to_linear(p_.ceiling_dbfs)) * 0.999f;
  const std::size_t n = buffer.frame_count();
  const long w = std::max(1L, std::lround(p_.tp_window_ms * 0.001 * sr_));
  const long half = std::max(1L, w / 2);
  const bool kick_freeze = p_.tp_kick_freeze && p_.tp_kick_freeze_amount > 0.0;
  const bool asym_hold = p_.tp_asym_hold && !kick_freeze;
  const long w_pre =
      asym_hold ? std::max(0L, std::lround(p_.tp_asym_pre_ms * 0.001 * sr_)) : w;
  const long w_post = asym_hold ? w : w;
  const long half_pre = asym_hold ? std::max(0L, w_pre / 2) : half;
  const long half_post = asym_hold ? std::max(1L, w_post / 2) : half;
  const bool lf_only = p_.tp_lf_hold && !kick_freeze;
  const long freeze_n =
      kick_freeze ? std::max(1L, std::lround(p_.tp_kick_freeze_ms * 0.001 * sr_)) : 0;
  const float freeze_amt = kick_freeze ? static_cast<float>(p_.tp_kick_freeze_amount) : 0.0f;
  std::vector<char> touched(n, 0);
  for (int iter = 0; iter < 4; ++iter) {
    const auto pk = reconstructed_peaks(buffer);
    float mx = 0.0f;
    for (float v : pk) mx = std::max(mx, v);
    if (iter == 0) tel_.tp_after_clip_dbtp = linear_to_db(mx);
    tel_.tp_after_dbtp = linear_to_db(mx);
    if (mx <= target / 0.999f) break;
    std::vector<float> req(n), gmin(n), g(n);
    for (std::size_t i = 0; i < n; ++i) req[i] = pk[i] > target ? target / pk[i] : 1.0f;
    if (!asym_hold) {
      // Legacy: sliding minimum over [i−w, i+w] (monotonic deque).
      std::vector<std::size_t> dq;
      std::size_t head = 0;
      for (std::size_t i = 0; i < n + static_cast<std::size_t>(w); ++i) {
        if (i < n) {
          while (dq.size() > head && req[dq.back()] >= req[i]) dq.pop_back();
          dq.push_back(i);
        }
        if (i >= static_cast<std::size_t>(w)) {
          const std::size_t c = i - static_cast<std::size_t>(w);
          while (dq[head] + static_cast<std::size_t>(2 * w) < i) ++head;
          gmin[c] = req[dq[head]];
        }
      }
      // Moving average over [i−half, i+half].
      double acc = 0.0;
      std::size_t cnt = 0;
      long lo = 0, hi = -1;
      for (long i = 0; i < static_cast<long>(n); ++i) {
        while (hi < std::min(static_cast<long>(n) - 1, i + half)) acc += gmin[++hi], ++cnt;
        while (lo < i - half) acc -= gmin[lo++], --cnt;
        g[i] = static_cast<float>(acc / static_cast<double>(cnt));
      }
    } else {
      // Asymmetric: min over [c−w_pre, c+w_post]; MA over [i−half_pre, i+half_post].
      for (long c = 0; c < static_cast<long>(n); ++c) {
        const long lo = std::max(0L, c - w_pre);
        const long hi = std::min(static_cast<long>(n) - 1, c + w_post);
        float m = 1.0f;
        for (long i = lo; i <= hi; ++i) m = std::min(m, req[static_cast<std::size_t>(i)]);
        gmin[static_cast<std::size_t>(c)] = m;
      }
      double acc = 0.0;
      std::size_t cnt = 0;
      long lo = 0, hi = -1;
      for (long i = 0; i < static_cast<long>(n); ++i) {
        while (hi < std::min(static_cast<long>(n) - 1, i + half_post)) acc += gmin[++hi], ++cnt;
        while (lo < i - half_pre) acc -= gmin[lo++], --cnt;
        g[static_cast<std::size_t>(i)] = static_cast<float>(acc / static_cast<double>(cnt));
      }
    }
    if (kick_freeze) {
      BandFilter kick_f;
      kick_f.prepare(sr_, 70.0, 120.0);
      OnsetDetector onset;
      onset.prepare(sr_, 5.0);
      long left = 0;
      for (std::size_t i = 0; i < n; ++i) {
        const double m =
            0.5 * (static_cast<double>(buffer.at(i, 0)) + static_cast<double>(buffer.at(i, 1)));
        const double strength = onset.process(kick_f.process(static_cast<float>(m)));
        if (strength > 0.0) left = freeze_n;
        if (left > 0) {
          g[i] = 1.0f - (1.0f - g[i]) * (1.0f - freeze_amt);
          --left;
        }
      }
    }
    if (!lf_only) {
      for (std::size_t i = 0; i < n; ++i) {
        if (g[i] < 1.0f) {
          buffer.at(i, 0) *= g[i];
          buffer.at(i, 1) *= g[i];
          touched[i] = 1;
        }
      }
    } else {
      // LR4 split (2× Butterworth LP / HP). Gain only the low band; recombine.
      BandFilter lp_l, lp_r, hp_l, hp_r;
      lp_l.prepare(sr_, 0.0, p_.tp_split_hz);
      lp_r.prepare(sr_, 0.0, p_.tp_split_hz);
      hp_l.prepare(sr_, p_.tp_split_hz, 0.0);
      hp_r.prepare(sr_, p_.tp_split_hz, 0.0);
      for (std::size_t i = 0; i < n; ++i) {
        const float l = buffer.at(i, 0);
        const float r = buffer.at(i, 1);
        float lo_l = lp_l.process(l);
        float lo_r = lp_r.process(r);
        const float hi_l = hp_l.process(l);
        const float hi_r = hp_r.process(r);
        if (g[i] < 1.0f) {
          lo_l *= g[i];
          lo_r *= g[i];
          touched[i] = 1;
        }
        buffer.at(i, 0) = lo_l + hi_l;
        buffer.at(i, 1) = lo_r + hi_r;
      }
    }
  }
  std::size_t t = 0;
  for (char c : touched) t += c;
  tel_.pct_samples_tp_shaped = n ? 100.0 * static_cast<double>(t) / static_cast<double>(n) : 0.0;
  return Status::Ok();
}

}  // namespace stemy::genres::trap
