#pragma once

// Deterministic synthetic Trap material for unit / e2e tests.

#include "stemy/audio/audio_buffer.h"
#include "stemy/dsp/limiter.h"
#include "stemy/genres/trap/trap_band_filter.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace stemy::test::trap {

inline constexpr double kPi = 3.14159265358979323846;

struct Lcg {
  std::uint32_t s;
  explicit Lcg(std::uint32_t seed) : s(seed) {}
  float next() {
    s = s * 1664525u + 1013904223u;
    return (static_cast<float>(s >> 8) / static_cast<float>(1u << 24)) * 2.0f - 1.0f;
  }
};

/// Mono component track (added to both channels by `mix`).
using Track = std::vector<float>;

inline Track silence(double seconds, std::uint32_t sr) {
  return Track(static_cast<std::size_t>(seconds * sr), 0.0f);
}

/// 808: sine at `freq` with exponential decay `decay_s`, retriggered every `period_s`.
inline Track make_808(double seconds, std::uint32_t sr, double freq, double decay_s,
                      double period_s, double amp, double offset_s = 0.0) {
  Track t = silence(seconds, sr);
  const std::size_t period = static_cast<std::size_t>(period_s * sr);
  for (std::size_t i = static_cast<std::size_t>(offset_s * sr); i < t.size(); ++i) {
    const std::size_t k = (i - static_cast<std::size_t>(offset_s * sr)) % period;
    const double tt = static_cast<double>(k) / sr;
    const double attack = std::min(1.0, tt / 0.003);
    t[i] += static_cast<float>(amp * attack * std::exp(-tt / decay_s) *
                               std::sin(2.0 * kPi * freq * tt));
  }
  return t;
}

/// Kick: 150→50 Hz pitch sweep, 60 ms decay.
inline Track make_kick(double seconds, std::uint32_t sr, double period_s, double amp,
                       double offset_s = 0.0) {
  Track t = silence(seconds, sr);
  const std::size_t period = static_cast<std::size_t>(period_s * sr);
  const std::size_t off = static_cast<std::size_t>(offset_s * sr);
  for (std::size_t i = off; i < t.size(); ++i) {
    const double tt = static_cast<double>((i - off) % period) / sr;
    const double phase = 2.0 * kPi * (50.0 * tt + 100.0 * 0.02 * (1.0 - std::exp(-tt / 0.02)));
    t[i] += static_cast<float>(amp * std::exp(-tt / 0.06) * std::sin(phase));
  }
  return t;
}

/// Snare: noise burst, band-limited by a crude 2-pole resonator ~3 kHz, 40 ms decay.
inline Track make_snare(double seconds, std::uint32_t sr, double period_s, double amp,
                        double offset_s, std::uint32_t seed = 7) {
  Track t = silence(seconds, sr);
  Lcg rng(seed);
  const std::size_t period = static_cast<std::size_t>(period_s * sr);
  const std::size_t off = static_cast<std::size_t>(offset_s * sr);
  double y1 = 0.0, y2 = 0.0;
  const double r = 0.97, w = 2.0 * kPi * 3000.0 / sr;
  for (std::size_t i = off; i < t.size(); ++i) {
    const double tt = static_cast<double>((i - off) % period) / sr;
    const double x = rng.next() * std::exp(-tt / 0.04);
    const double y = x + 2.0 * r * std::cos(w) * y1 - r * r * y2;
    y2 = y1;
    y1 = y;
    t[i] += static_cast<float>(amp * 0.15 * y);
  }
  return t;
}

/// Vocal-like harmonic tone (200 Hz, 10 harmonics) with optional sibilant
/// 6–9 kHz noise bursts every `sib_period_s` (0 = none).
inline Track make_vocal(double seconds, std::uint32_t sr, double amp, double sib_period_s,
                        double sib_amp, std::uint32_t seed = 11) {
  Track t = silence(seconds, sr);
  Lcg rng(seed);
  double y1 = 0.0, y2 = 0.0;
  const double r = 0.9, w = 2.0 * kPi * 7500.0 / sr;
  for (std::size_t i = 0; i < t.size(); ++i) {
    const double tt = static_cast<double>(i) / sr;
    double v = 0.0;
    for (int h = 1; h <= 10; ++h) v += std::sin(2.0 * kPi * 200.0 * h * tt) / h;
    const double syll = 0.6 + 0.4 * std::sin(2.0 * kPi * 2.0 * tt);
    t[i] += static_cast<float>(amp * 0.3 * v * syll);
    if (sib_period_s > 0.0) {
      const double k = std::fmod(tt, sib_period_s);
      const double env = k < 0.08 ? std::sin(kPi * k / 0.08) : 0.0;
      const double x = rng.next() * env;
      const double y = x + 2.0 * r * std::cos(w) * y1 - r * r * y2;
      y2 = y1;
      y1 = y;
      t[i] += static_cast<float>(sib_amp * 0.2 * y);
    }
  }
  return t;
}

/// Hi-hat: short high noise ticks (keeps a realistic top end).
inline Track make_hats(double seconds, std::uint32_t sr, double period_s, double amp,
                       std::uint32_t seed = 3) {
  Track t = silence(seconds, sr);
  Lcg rng(seed);
  const std::size_t period = static_cast<std::size_t>(period_s * sr);
  float prev = 0.0f;
  for (std::size_t i = 0; i < t.size(); ++i) {
    const double tt = static_cast<double>(i % period) / sr;
    const float n = rng.next();
    t[i] += static_cast<float>(amp * std::exp(-tt / 0.015)) * (n - prev);
    prev = n;
  }
  return t;
}

inline audio::AudioBuffer mix(const std::vector<const Track*>& tracks, float width = 0.1f) {
  std::size_t n = 0;
  for (const auto* t : tracks) n = std::max(n, t->size());
  audio::AudioBuffer b(n, 2);
  for (const auto* t : tracks) {
    for (std::size_t i = 0; i < t->size(); ++i) {
      b.at(i, 0) += (*t)[i];
      b.at(i, 1) += (*t)[i];
    }
  }
  // Mild decorrelated side component above the low end (keeps LF mono).
  if (width > 0.0f && !tracks.empty()) {
    const Track& last = *tracks.back();
    for (std::size_t i = 1; i < last.size(); ++i) {
      const float s = width * (last[i] - last[i - 1]);
      b.at(i, 0) += s;
      b.at(i, 1) -= s;
    }
  }
  return b;
}

inline void scale_to_peak(audio::AudioBuffer& b, float peak) {
  float pk = 0.0f;
  for (std::size_t i = 0; i < b.sample_count(); ++i) pk = std::max(pk, std::fabs(b.data()[i]));
  if (pk <= 0.0f) return;
  const float g = peak / pk;
  for (std::size_t i = 0; i < b.sample_count(); ++i) b.data()[i] *= g;
}

/// Open premaster: sustained split 808 + kick + snare + vocal, peaks at −6 dBFS.
inline audio::AudioBuffer open_premaster(std::uint32_t sr, double seconds = 12.0) {
  const auto b808 = make_808(seconds, sr, 45.0, 0.6, 1.0, 0.5);
  const auto kick = make_kick(seconds, sr, 0.5, 0.35, 0.25);
  const auto snare = make_snare(seconds, sr, 1.0, 0.5, 0.5);
  const auto voc = make_vocal(seconds, sr, 0.25, 0.0, 0.0);
  const auto hats = make_hats(seconds, sr, 0.125, 0.05);
  auto b = mix({&b808, &kick, &snare, &hats, &voc});
  // Quieter first half (verse) → loudness range like a real premaster.
  for (std::size_t i = 0; i < b.frame_count() / 2; ++i) {
    b.at(i, 0) *= 0.45f;
    b.at(i, 1) *= 0.45f;
  }
  scale_to_peak(b, 0.5f);
  return b;
}

/// Hard-clipped hot mix (flat tops at 0.95).
inline audio::AudioBuffer clipped_input(std::uint32_t sr, double seconds = 12.0) {
  auto b = open_premaster(sr, seconds);
  for (std::size_t i = 0; i < b.sample_count(); ++i) {
    b.data()[i] = std::clamp(b.data()[i] * 6.0f, -0.95f, 0.95f);
  }
  return b;
}

/// Already-mastered mix: constant arrangement (small loudness range) pushed
/// +14 dB into the shared lookahead limiter at −0.3 dBFS (dense, low PLR, no flat tops).
inline audio::AudioBuffer mastered_input(std::uint32_t sr, double seconds = 12.0) {
  const auto b808 = make_808(seconds, sr, 45.0, 0.6, 1.0, 0.5);
  const auto kick = make_kick(seconds, sr, 0.5, 0.35, 0.25);
  const auto snare = make_snare(seconds, sr, 1.0, 0.5, 0.5);
  const auto voc = make_vocal(seconds, sr, 0.25, 0.0, 0.0);
  const auto hats = make_hats(seconds, sr, 0.125, 0.05);
  auto b = mix({&b808, &kick, &snare, &hats, &voc});
  scale_to_peak(b, 5.0f);  // +14 dB over full scale into the limiter
  dsp::LimiterParams lp;
  lp.enabled = true;
  lp.ceiling_dbfs = -0.3;
  lp.release_ms = 60.0;
  lp.lookahead_ms = 1.5;
  dsp::Limiter lim;
  (void)lim.prepare(sr, lp);
  (void)lim.process(b);
  return b;
}

/// RMS (dBFS) of the Mid signal in [lo, hi] Hz over frames [start, end).
inline double band_rms_db(const audio::AudioBuffer& b, double sr, double lo, double hi,
                          std::size_t start = 0, std::size_t end = 0) {
  genres::trap::BandFilter f;
  f.prepare(sr, lo, hi);
  if (end == 0 || end > b.frame_count()) end = b.frame_count();
  double acc = 0.0;
  std::size_t n = 0;
  for (std::size_t i = 0; i < end; ++i) {
    const float y = f.process(0.5f * (b.at(i, 0) + b.at(i, 1)));
    if (i >= start) {
      acc += static_cast<double>(y) * y;
      ++n;
    }
  }
  return n ? 10.0 * std::log10(std::max(acc / n, 1e-20)) : -200.0;
}

}  // namespace stemy::test::trap
