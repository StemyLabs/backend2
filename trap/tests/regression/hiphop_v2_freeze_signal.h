#pragma once

// Deterministic probe signal for the Hip-Hop v2 freeze guard. Golden values in
// hiphop_v2_freeze_test.cpp were captured by rendering this exact signal with the
// STEMY_HIPHOP_FINAL_HANDOFF_V2 tag build. Do not change this generator.

#include "stemy/audio/audio_buffer.h"

#include <cmath>
#include <cstdint>

namespace stemy::test {

inline audio::AudioBuffer make_hiphop_freeze_signal(double scale = 1.0) {
  constexpr std::uint32_t kSr = 48000;
  constexpr double kPi = 3.14159265358979323846;
  const std::size_t n = 6 * kSr;
  audio::AudioBuffer b(n, 2);
  std::uint32_t s = 20260923u;
  for (std::size_t i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / kSr;
    s = s * 1664525u + 1013904223u;
    const double noise = (static_cast<double>(s >> 8) / static_cast<double>(1u << 24)) - 0.5;
    const double env = 0.6 + 0.4 * std::sin(2.0 * kPi * 0.5 * t);
    const double low = 0.3 * env * std::sin(2.0 * kPi * 55.0 * t);
    const double mid = 0.1 * std::sin(2.0 * kPi * 1000.0 * t);
    b.at(i, 0) = static_cast<float>(scale * (low + mid + 0.05 * noise));
    b.at(i, 1) = static_cast<float>(scale * (low + mid - 0.05 * noise));
  }
  return b;
}

inline constexpr std::size_t kFreezeProbeIndices[] = {1000, 50000, 100000, 200000, 287999};

}  // namespace stemy::test
