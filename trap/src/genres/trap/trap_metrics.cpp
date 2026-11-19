#include "stemy/genres/trap/trap_metrics.h"

#include "stemy/core/dsp_math.h"
#include "stemy/fft/fft_engine.h"
#include "stemy/genres/trap/trap_band_filter.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace stemy::genres::trap {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kEps = 1e-20;

double pow_db(double p) { return 10.0 * std::log10(std::max(p, kEps)); }

double percentile(std::vector<double> v, double q) {
  if (v.empty()) return 0.0;
  std::sort(v.begin(), v.end());
  const double pos = q / 100.0 * static_cast<double>(v.size() - 1);
  const auto lo = static_cast<std::size_t>(std::floor(pos));
  const auto hi = std::min(lo + 1, v.size() - 1);
  const double t = pos - static_cast<double>(lo);
  return v[lo] * (1.0 - t) + v[hi] * t;
}

template <typename T>
double percentile_of(const std::vector<T>& v, double q) {
  return percentile(std::vector<double>(v.begin(), v.end()), q);
}

// BS.1770-4 K-weighting, derived for arbitrary sample rate.
void k_weight_coeffs(double sr, dsp::BiquadCoeffs& s1, dsp::BiquadCoeffs& s2) {
  {
    const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
    const double K = std::tan(kPi * f0 / sr);
    const double Vh = std::pow(10.0, G / 20.0);
    const double Vb = std::pow(Vh, 0.4996667741545416);
    const double a0 = 1.0 + K / Q + K * K;
    s1.b0 = (Vh + Vb * K / Q + K * K) / a0;
    s1.b1 = 2.0 * (K * K - Vh) / a0;
    s1.b2 = (Vh - Vb * K / Q + K * K) / a0;
    s1.a1 = 2.0 * (K * K - 1.0) / a0;
    s1.a2 = (1.0 - K / Q + K * K) / a0;
  }
  {
    const double f0 = 38.13547087602444, Q = 0.5003270373238773;
    const double K = std::tan(kPi * f0 / sr);
    const double a0 = 1.0 + K / Q + K * K;
    s2.b0 = 1.0;
    s2.b1 = -2.0;
    s2.b2 = 1.0;
    s2.a1 = 2.0 * (K * K - 1.0) / a0;
    s2.a2 = (1.0 - K / Q + K * K) / a0;
  }
}

/// Frame RMS envelope in dBFS of a band-filtered Mid signal.
std::vector<float> band_envelope_db(const std::vector<float>& mid, double sr, double lo,
                                    double hi, std::size_t frame) {
  BandFilter f;
  f.prepare(sr, lo, hi);
  const std::size_t n = mid.size() / frame;
  std::vector<float> env(n);
  for (std::size_t k = 0; k < n; ++k) {
    double acc = 0.0;
    for (std::size_t j = 0; j < frame; ++j) {
      const double y = f.process(mid[k * frame + j]);
      acc += y * y;
    }
    env[k] = static_cast<float>(pow_db(acc / static_cast<double>(frame)));
  }
  return env;
}

/// Band power per frame (linear mean square).
std::vector<double> band_power(const std::vector<float>& mid, double sr, double lo, double hi,
                               std::size_t frame) {
  BandFilter f;
  f.prepare(sr, lo, hi);
  const std::size_t n = mid.size() / frame;
  std::vector<double> p(n);
  for (std::size_t k = 0; k < n; ++k) {
    double acc = 0.0;
    for (std::size_t j = 0; j < frame; ++j) {
      const double y = f.process(mid[k * frame + j]);
      acc += y * y;
    }
    p[k] = acc / static_cast<double>(frame);
  }
  return p;
}

/// Onset = rise ≥ rise_db over 30 ms, above a floor, minimum spacing (100 fps).
std::vector<int> detect_onsets(const std::vector<float>& env, double min_gap_s, double rise_db,
                               double floor_db) {
  constexpr int kLag = 3;
  std::vector<int> idx;
  long last = -1000000;
  const long gap = static_cast<long>(min_gap_s * 100.0);
  for (std::size_t i = kLag; i < env.size(); ++i) {
    const double r = env[i] - env[i - kLag];
    if (r >= rise_db && env[i] > floor_db) {
      const long base = static_cast<long>(i) - kLag;
      if (base - last >= gap) {
        idx.push_back(static_cast<int>(i));
        last = base;
      }
    }
  }
  return idx;
}

double decay_ms(const std::vector<float>& env, int i, double drop_db = 10.0) {
  const std::size_t n = env.size();
  const std::size_t start = static_cast<std::size_t>(i);
  const std::size_t end = std::min(n, start + 150);
  if (end <= start + 2) return 0.0;
  std::size_t pk = start;
  for (std::size_t j = start; j < std::min(end, start + 6); ++j) {
    if (env[j] > env[pk]) pk = j;
  }
  for (std::size_t j = pk; j < end; ++j) {
    if (env[j] < env[pk] - drop_db) return static_cast<double>(j - pk) * 10.0;
  }
  return static_cast<double>(end - pk) * 10.0;
}

double robust_floor(const std::vector<float>& env) { return percentile_of(env, 95.0) - 30.0; }

}  // namespace

double onset_rise_db(const std::vector<float>& env, int i) {
  if (i < 0 || static_cast<std::size_t>(i) >= env.size()) return 0.0;
  const std::size_t s = static_cast<std::size_t>(i);
  float pre = env[s];
  for (std::size_t j = (s >= 5 ? s - 5 : 0); j <= s; ++j) pre = std::min(pre, env[j]);
  float pk = env[s];
  for (std::size_t j = s; j < std::min(env.size(), s + 6); ++j) pk = std::max(pk, env[j]);
  return static_cast<double>(pk - pre);
}

Status compute_trap_metrics(const audio::AudioBuffer& buffer, std::uint32_t sample_rate,
                            const analysis::AnalysisResult& base, double lossy_min_step_db,
                            double lossy_min_depth_db, TrapMetrics& out) {
  if (buffer.channel_count() != 2 || sample_rate == 0) {
    return Status::Error("compute_trap_metrics: stereo buffer and sample rate required");
  }
  const double sr = static_cast<double>(sample_rate);
  const std::size_t n = buffer.frame_count();
  if (n < static_cast<std::size_t>(sr)) {
    return Status::Error("compute_trap_metrics: need at least 1 s of audio");
  }
  out = TrapMetrics{};
  out.sample_rate = sample_rate;
  out.duration_s = static_cast<double>(n) / sr;
  out.lufs_i = base.integrated_loudness_lufs.value_or(-70.0);
  out.true_peak_dbtp = base.true_peak_dbtp.value_or(-120.0);
  out.sample_peak_dbfs = base.sample_peak_dbfs.value_or(-120.0);
  out.rms_dbfs = base.rms_dbfs.value_or(-120.0);
  out.crest_db = base.crest_factor_db.value_or(0.0);
  out.stereo_correlation = base.stereo_correlation.value_or(1.0);
  out.lf_correlation = base.lf_stereo_correlation.value_or(1.0);

  std::vector<float> mid(n);
  double dc = 0.0;
  for (std::size_t i = 0; i < n; ++i) {
    mid[i] = 0.5f * (buffer.at(i, 0) + buffer.at(i, 1));
    dc += mid[i];
  }
  out.dc_offset_dbfs = linear_to_db(std::fabs(dc / static_cast<double>(n)));

  // ---- Short-term loudness (3 s window, 1 s hop over 100 ms blocks) ----
  {
    dsp::BiquadCoeffs c1, c2;
    k_weight_coeffs(sr, c1, c2);
    dsp::BiquadFilter f1[2], f2[2];
    for (int c = 0; c < 2; ++c) {
      f1[c].set_coeffs(c1);
      f2[c].set_coeffs(c2);
    }
    const std::size_t blk = static_cast<std::size_t>(0.1 * sr);
    std::vector<double> blocks(n / blk);
    for (std::size_t b = 0; b < blocks.size(); ++b) {
      double acc = 0.0;
      for (std::size_t j = 0; j < blk; ++j) {
        const std::size_t i = b * blk + j;
        for (int c = 0; c < 2; ++c) {
          const double y = f2[c].process(f1[c].process(buffer.at(i, static_cast<std::uint16_t>(c))));
          acc += y * y;
        }
      }
      blocks[b] = acc / static_cast<double>(blk);
    }
    std::vector<double> st;
    for (std::size_t s = 0; s + 30 <= blocks.size(); s += 10) {
      double m = 0.0;
      for (std::size_t j = 0; j < 30; ++j) m += blocks[s + j];
      st.push_back(-0.691 + pow_db(m / 30.0));
    }
    if (st.empty() && !blocks.empty()) {
      st.push_back(-0.691 + pow_db(std::accumulate(blocks.begin(), blocks.end(), 0.0) /
                                   static_cast<double>(blocks.size())));
    }
    std::vector<double> gated;
    for (double v : st) if (v > -70.0) gated.push_back(v);
    if (!gated.empty()) {
      out.st_max_lufs = *std::max_element(gated.begin(), gated.end());
      out.st_p50_lufs = percentile(gated, 50.0);
      double mean_p = 0.0;
      for (double v : gated) mean_p += std::pow(10.0, (v + 0.691) / 10.0);
      const double rel = -0.691 + pow_db(mean_p / static_cast<double>(gated.size())) - 20.0;
      std::vector<double> rg;
      for (double v : gated) if (v > rel) rg.push_back(v);
      out.lra_lu = rg.empty() ? 0.0 : percentile(rg, 95.0) - percentile(rg, 10.0);
    }
    out.psr_db = out.true_peak_dbtp - out.st_max_lufs;
    out.plr_db = out.true_peak_dbtp - out.lufs_i;
  }

  // ---- Density: 400 ms crest, near-peak frames, flat tops ----
  {
    double file_peak = 0.0;
    for (std::size_t i = 0; i < buffer.sample_count(); ++i) {
      file_peak = std::max(file_peak, static_cast<double>(std::fabs(buffer.data()[i])));
    }
    const std::size_t f400 = static_cast<std::size_t>(0.4 * sr);
    std::vector<double> crest, rms400;
    for (std::size_t s = 0; s + f400 <= n; s += f400) {
      double pk = 0.0, acc = 0.0;
      for (std::size_t i = s; i < s + f400; ++i) {
        const double l = buffer.at(i, 0), r = buffer.at(i, 1);
        pk = std::max({pk, std::fabs(l), std::fabs(r)});
        acc += 0.5 * (l * l + r * r);
      }
      const double rms = std::sqrt(acc / static_cast<double>(f400));
      rms400.push_back(linear_to_db(rms));
      if (rms > 0.01) crest.push_back(linear_to_db(pk / rms));
    }
    out.crest400_p10_db = percentile(crest, 10.0);
    out.crest400_p50_db = percentile(crest, 50.0);
    out.crest400_p90_db = percentile(crest, 90.0);
    out.rms400_p90_dbfs = percentile(rms400, 90.0);

    const std::size_t f50 = static_cast<std::size_t>(0.05 * sr);
    const double near = file_peak * db_to_linear(-1.0);
    std::size_t frames = 0, hits = 0;
    for (std::size_t s = 0; s + f50 <= n; s += f50) {
      double pk = 0.0;
      for (std::size_t i = s; i < s + f50; ++i) {
        pk = std::max({pk, static_cast<double>(std::fabs(buffer.at(i, 0))),
                       static_cast<double>(std::fabs(buffer.at(i, 1)))});
      }
      ++frames;
      if (pk >= near) ++hits;
    }
    out.near_peak_frame_ratio = frames ? static_cast<double>(hits) / frames : 0.0;

    // Flattened crests: runs within 0.01 dB of the file peak lasting ≥ 0.5 ms.
    // A natural crest of content ≥ 30 Hz stays inside 0.01 dB for < 0.47 ms, so
    // longer runs mean the peaks were pinned (clipped or brick-wall limited).
    const double flat = file_peak * (1.0 - 1e-3);
    const int min_run = std::max(3, static_cast<int>(std::ceil(0.0005 * sr)));
    int runs = 0;
    for (std::uint16_t c = 0; c < 2; ++c) {
      int len = 0;
      for (std::size_t i = 0; i <= n; ++i) {
        const bool at = i < n && file_peak > 0.0 && std::fabs(buffer.at(i, c)) >= flat;
        if (at) {
          ++len;
        } else {
          if (len >= min_run) ++runs;
          len = 0;
        }
      }
    }
    out.flat_top_runs = runs;
    out.flat_top_runs_per_min = runs / (out.duration_s / 60.0);
  }

  // ---- Long-term spectrum (Welch, Hann, 16384 / hop 8192) ----
  {
    constexpr std::size_t kN = 16384;
    auto fft = fft::create_default_fft_engine(kN);
    if (!fft) return Status::Error("compute_trap_metrics: FFT unavailable");
    std::vector<float> win(kN), frame(kN), spec(kN);
    for (std::size_t i = 0; i < kN; ++i) {
      win[i] = static_cast<float>(0.5 * (1.0 - std::cos(2.0 * kPi * i / (kN - 1))));
    }
    std::vector<double> psd(kN / 2, 0.0);
    std::size_t count = 0;
    for (std::size_t s = 0; s + kN <= n; s += kN / 2) {
      for (std::size_t i = 0; i < kN; ++i) frame[i] = mid[s + i] * win[i];
      if (auto st = fft->forward_real(frame.data(), spec.data(), kN); !st) return st;
      for (std::size_t k = 1; k < kN / 2; ++k) {
        psd[k] += static_cast<double>(spec[2 * k]) * spec[2 * k] +
                  static_cast<double>(spec[2 * k + 1]) * spec[2 * k + 1];
      }
      ++count;
    }
    if (count == 0) {
      std::fill(frame.begin(), frame.end(), 0.0f);
      for (std::size_t i = 0; i < std::min(n, kN); ++i) frame[i] = mid[i] * win[i];
      if (auto st = fft->forward_real(frame.data(), spec.data(), kN); !st) return st;
      for (std::size_t k = 1; k < kN / 2; ++k) {
        psd[k] = static_cast<double>(spec[2 * k]) * spec[2 * k] +
                 static_cast<double>(spec[2 * k + 1]) * spec[2 * k + 1];
      }
    }
    const double bin_hz = sr / static_cast<double>(kN);
    auto band_sum = [&](double lo, double hi) {
      double acc = 0.0;
      for (std::size_t k = 1; k < kN / 2; ++k) {
        const double f = bin_hz * static_cast<double>(k);
        if (f >= lo && f < hi) acc += psd[k];
      }
      return acc;
    };
    const double b[9] = {band_sum(20, 45),     band_sum(45, 70),     band_sum(70, 120),
                         band_sum(120, 250),   band_sum(250, 500),   band_sum(500, 2000),
                         band_sum(2000, 5000), band_sum(5000, 8000), band_sum(8000, 16000)};
    const double tot = std::max(kEps, std::accumulate(std::begin(b), std::end(b), 0.0));
    out.share_sub_20_45 = b[0] / tot;
    out.share_808_45_70 = b[1] / tot;
    out.share_lowbass_70_120 = b[2] / tot;
    out.share_body_120_250 = b[3] / tot;
    out.share_lowmid_250_500 = b[4] / tot;
    out.share_mid_500_2k = b[5] / tot;
    out.share_presence_2k_5k = b[6] / tot;
    out.share_highmid_5k_8k = b[7] / tot;
    out.share_air_8k_16k = b[8] / tot;
    const double sub20 = band_sum(1.0, 20.0);
    out.share_below_20hz = sub20 / std::max(kEps, band_sum(1.0, 16000.0));
    const double low = b[0] + b[1] + b[2];
    out.low_vs_rest_db = pow_db(low) - pow_db(tot - low);
    out.lowmid_vs_mids_db = pow_db(b[4]) - pow_db(b[5] + b[6]);

    double best = -1.0;
    for (std::size_t k = 1; k < kN / 2; ++k) {
      const double f = bin_hz * static_cast<double>(k);
      if (f >= 25.0 && f <= 100.0 && psd[k] > best) {
        best = psd[k];
        out.low_peak_hz = f;
      }
    }

    // 1 kHz band levels relative to the 1–4 kHz mean bin power.
    auto band_mean = [&](double lo, double hi) {
      double acc = 0.0;
      std::size_t cnt = 0;
      for (std::size_t k = 1; k < kN / 2; ++k) {
        const double f = bin_hz * static_cast<double>(k);
        if (f >= lo && f < hi) {
          acc += psd[k];
          ++cnt;
        }
      }
      return cnt ? acc / static_cast<double>(cnt) : 0.0;
    };
    const double ref = pow_db(band_mean(1000.0, 4000.0));
    const int nbands = static_cast<int>(std::floor(0.5 * sr / 1000.0));
    out.khz_band_rel_db.resize(static_cast<std::size_t>(nbands));
    for (int k = 0; k < nbands; ++k) {
      out.khz_band_rel_db[static_cast<std::size_t>(k)] =
          pow_db(band_mean(1000.0 * k, 1000.0 * (k + 1))) - ref;
    }
    // Lossy brick-wall: sharp step between adjacent bands at/above 12 kHz.
    // Converters roll off near Nyquist; only a step at or below 19 kHz (and
    // 0.85 × Nyquist) is treated as a lossy-codec brick wall.
    const int max_cut_k = std::min(19, static_cast<int>(std::floor(0.85 * 0.5 * sr / 1000.0)));
    for (int k = 12; k + 1 < nbands && k + 1 <= max_cut_k; ++k) {
      const double a = out.khz_band_rel_db[static_cast<std::size_t>(k)];
      const double c = out.khz_band_rel_db[static_cast<std::size_t>(k + 1)];
      if (a - c >= lossy_min_step_db && c <= -lossy_min_depth_db) {
        out.hf_cutoff_hz = 1000.0 * (k + 1);
        out.lossy_cutoff_detected = true;
        break;
      }
    }
  }

  // ---- Low end, transients (10 ms envelopes) ----
  const std::size_t f10 = static_cast<std::size_t>(0.01 * sr);
  {
    // Low band signal crest.
    BandFilter lowf;
    lowf.prepare(sr, 20.0, 120.0);
    double pk = 0.0, acc = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
      const double y = lowf.process(mid[i]);
      pk = std::max(pk, std::fabs(y));
      acc += y * y;
    }
    const double rms = std::sqrt(acc / static_cast<double>(n));
    out.low_crest_db = rms > 0.0 ? linear_to_db(pk / rms) : 0.0;

    out.env_low_db = band_envelope_db(mid, sr, 20.0, 120.0, f10);
    out.env_kick_db = band_envelope_db(mid, sr, 70.0, 120.0, f10);
    out.env_snap_db = band_envelope_db(mid, sr, 1500.0, 8000.0, f10);
    const auto env_sub = band_envelope_db(mid, sr, 20.0, 70.0, f10);
    out.band_20_50_p90_dbfs = percentile_of(band_envelope_db(mid, sr, 20.0, 50.0, f10), 90.0);
    out.band_40_75_p90_dbfs = percentile_of(band_envelope_db(mid, sr, 40.0, 75.0, f10), 90.0);
    out.band_20_75_p90_dbfs = percentile_of(band_envelope_db(mid, sr, 20.0, 75.0, f10), 90.0);

    const auto& el = out.env_low_db;
    const double low_floor = robust_floor(el);
    const auto low_on = detect_onsets(el, 0.12, 6.0, low_floor);
    std::vector<double> decays;
    for (int i : low_on) decays.push_back(decay_ms(el, i));
    out.low_decay_p50_ms = percentile(decays, 50.0);
    out.low_decay_p75_ms = percentile(decays, 75.0);
    out.low_onsets_per_s = static_cast<double>(low_on.size()) / out.duration_s;

    // Sustain: active frames within 6 dB of the trailing 1 s max.
    std::size_t active = 0, sustained = 0;
    std::vector<double> sub_active;
    for (std::size_t i = 0; i < el.size(); ++i) {
      if (el[i] <= low_floor) continue;
      ++active;
      float m = el[i];
      for (std::size_t j = (i >= 100 ? i - 100 : 0); j <= i; ++j) m = std::max(m, el[j]);
      if (el[i] > m - 6.0f) ++sustained;
      if (i < env_sub.size()) sub_active.push_back(env_sub[i]);
    }
    out.low_sustain_ratio = active ? static_cast<double>(sustained) / active : 0.0;
    if (!sub_active.empty()) {
      const double mean = std::accumulate(sub_active.begin(), sub_active.end(), 0.0) /
                          static_cast<double>(sub_active.size());
      double var = 0.0;
      for (double v : sub_active) var += (v - mean) * (v - mean);
      out.sub_env_std_db = std::sqrt(var / static_cast<double>(sub_active.size()));
    }

    out.kick_band_p95_dbfs = percentile_of(out.env_kick_db, 95.0);
    out.kick_onsets = detect_onsets(out.env_kick_db, 0.12, 6.0, robust_floor(out.env_kick_db));
    out.kick_onsets_per_s = static_cast<double>(out.kick_onsets.size()) / out.duration_s;
    std::vector<double> kr;
    for (int i : out.kick_onsets) kr.push_back(onset_rise_db(out.env_kick_db, i));
    out.kick_rise_p50_db = percentile(kr, 50.0);

    const auto sub_on = detect_onsets(env_sub, 0.12, 6.0, robust_floor(env_sub));
    std::size_t coinc = 0;
    for (int k : out.kick_onsets) {
      const auto it = std::lower_bound(sub_on.begin(), sub_on.end(), k - 3);
      if (it != sub_on.end() && *it <= k + 3) ++coinc;
    }
    out.kick_sub_coincidence =
        out.kick_onsets.empty() ? 0.0 : static_cast<double>(coinc) / out.kick_onsets.size();

    out.snap_onsets = detect_onsets(out.env_snap_db, 0.08, 8.0, robust_floor(out.env_snap_db));
    out.snap_onsets_per_s = static_cast<double>(out.snap_onsets.size()) / out.duration_s;
    std::vector<double> sr_;
    for (int i : out.snap_onsets) sr_.push_back(onset_rise_db(out.env_snap_db, i));
    out.snap_rise_p50_db = percentile(sr_, 50.0);
  }

  // ---- Vocal / presence (50 ms frames) ----
  {
    const std::size_t f50 = static_cast<std::size_t>(0.05 * sr);
    const auto full = band_power(mid, sr, 20.0, 0.0, f50);
    const auto voc = band_power(mid, sr, 300.0, 4000.0, f50);
    const auto lowm = band_power(mid, sr, 1000.0, 2500.0, f50);
    const auto pres = band_power(mid, sr, 2500.0, 5000.0, f50);
    const auto sib = band_power(mid, sr, 5000.0, std::min(10000.0, 0.45 * sr), f50);
    const auto voc_lo = band_power(mid, sr, 300.0, 2500.0, f50);
    const auto voc_hi = band_power(mid, sr, 300.0, 5000.0, f50);
    std::vector<double> full_db(full.size());
    for (std::size_t i = 0; i < full.size(); ++i) full_db[i] = pow_db(full[i]);
    const double act_floor = percentile(full_db, 95.0) - 30.0;
    const double live_floor = percentile(full_db, 20.0);
    std::vector<double> vrel, pvl, psh, ssh, pdb, sdb, prv, srv;
    for (std::size_t i = 0; i < full.size(); ++i) {
      if (full_db[i] > act_floor) vrel.push_back(pow_db(voc[i]) - full_db[i]);
      if (full_db[i] > live_floor) {
        pvl.push_back(pow_db(pres[i]) - pow_db(lowm[i]));
        psh.push_back(pres[i] / std::max(full[i], kEps));
        ssh.push_back(sib[i] / std::max(full[i], kEps));
        pdb.push_back(pow_db(pres[i]));
        sdb.push_back(pow_db(sib[i]));
        prv.push_back(pres[i] / std::max(voc_lo[i], kEps));
        srv.push_back(sib[i] / std::max(voc_hi[i], kEps));
      }
    }
    out.vocal_rel_p50_db = percentile(vrel, 50.0);
    out.presence_vs_lowmid_p50_db = percentile(pvl, 50.0);
    out.presence_share_p95 = percentile(psh, 95.0);
    out.sibilance_share_p95 = percentile(ssh, 95.0);
    out.presence_rel_vocal_p95 = percentile(prv, 95.0);
    out.sibilance_rel_vocal_p95 = percentile(srv, 95.0);
    out.presence_p95_dbfs = percentile(pdb, 95.0);
    out.sibilance_p95_dbfs = percentile(sdb, 95.0);
  }
  return Status::Ok();
}

TrapDelta compare_trap_metrics(const TrapMetrics& in, const TrapMetrics& o) {
  TrapDelta d;
  d.lufs_change = o.lufs_i - in.lufs_i;

  auto paired_loss = [](const std::vector<float>& ein, const std::vector<float>& eout,
                        const std::vector<int>& onsets, int& pairs) {
    std::vector<double> loss;
    for (int i : onsets) {
      if (static_cast<std::size_t>(i) + 6 >= eout.size()) continue;
      loss.push_back(onset_rise_db(ein, i) - onset_rise_db(eout, i));
    }
    pairs = static_cast<int>(loss.size());
    return loss.size() >= 3 ? percentile(loss, 50.0) : 0.0;
  };
  d.kick_rise_loss_db = paired_loss(in.env_kick_db, o.env_kick_db, in.kick_onsets, d.kick_pairs);
  d.snap_rise_loss_db = paired_loss(in.env_snap_db, o.env_snap_db, in.snap_onsets, d.snap_pairs);

  // Local crest proxy on kick envelope (~40 ms / 4 frames @ 100 fps). Scale-ish
  // invariant in the band; used only for experimental search ranking (not a gate).
  {
    auto env_crest = [](const std::vector<float>& env, int i) -> double {
      if (env.empty() || i < 0) return 0.0;
      const int a = std::max(0, i - 1);
      const int b = std::min(static_cast<int>(env.size()), i + 4);
      if (b <= a) return 0.0;
      float pk = env[static_cast<std::size_t>(a)];
      double acc = 0.0;
      int n = 0;
      for (int j = a; j < b; ++j) {
        pk = std::max(pk, env[static_cast<std::size_t>(j)]);
        acc += std::pow(10.0, static_cast<double>(env[static_cast<std::size_t>(j)]) / 10.0);
        ++n;
      }
      const double rms_db = n ? 10.0 * std::log10(acc / static_cast<double>(n) + 1e-20) : -120.0;
      return static_cast<double>(pk) - rms_db;
    };
    std::vector<double> drops;
    for (int i : in.kick_onsets) {
      if (static_cast<std::size_t>(i) + 4 >= o.env_kick_db.size()) continue;
      drops.push_back(env_crest(in.env_kick_db, i) - env_crest(o.env_kick_db, i));
    }
    d.local_crest_events = static_cast<int>(drops.size());
    if (drops.size() >= 3) {
      double sum = 0.0;
      for (double v : drops) sum += v;
      d.local_crest_drop_mean_db = sum / static_cast<double>(drops.size());
      d.local_crest_drop_p90_db = percentile(drops, 90.0);
    }
  }

  {
    const std::size_t m = std::min(in.env_low_db.size(), o.env_low_db.size());
    const double floor = robust_floor(in.env_low_db);
    std::vector<double> diff;
    for (std::size_t i = 0; i < m; ++i) {
      if (in.env_low_db[i] > floor) diff.push_back(o.env_low_db[i] - in.env_low_db[i]);
    }
    if (!diff.empty()) {
      const double med = percentile(diff, 50.0);
      double acc = 0.0;
      for (double v : diff) acc += (v - med) * (v - med);
      d.low_pumping_db = std::sqrt(acc / static_cast<double>(diff.size()));
    }
  }
  d.low_crest_change_db = o.low_crest_db - in.low_crest_db;
  d.low_energy_change_db = o.low_vs_rest_db - in.low_vs_rest_db;
  d.lowmid_growth_db = o.lowmid_vs_mids_db - in.lowmid_vs_mids_db;
  d.presence_growth_db = pow_db(o.presence_rel_vocal_p95) - pow_db(in.presence_rel_vocal_p95);
  d.sibilance_growth_db = pow_db(o.sibilance_rel_vocal_p95) - pow_db(in.sibilance_rel_vocal_p95);
  d.vocal_change_db = o.vocal_rel_p50_db - in.vocal_rel_p50_db;

  auto mean_rel = [](const std::vector<double>& v, int lo_k, int hi_k) {
    double acc = 0.0;
    int cnt = 0;
    for (int k = lo_k; k < hi_k && k < static_cast<int>(v.size()); ++k) {
      acc += std::pow(10.0, v[static_cast<std::size_t>(k)] / 10.0);
      ++cnt;
    }
    return cnt ? pow_db(acc / cnt) : -120.0;
  };
  int hf_top = 12;
  if (in.lossy_cutoff_detected) {
    hf_top = std::min(hf_top, static_cast<int>(in.hf_cutoff_hz / 1000.0) - 1);
  }
  if (hf_top > 6) {
    d.hf_change_db = mean_rel(o.khz_band_rel_db, 6, hf_top) - mean_rel(in.khz_band_rel_db, 6, hf_top);
  }
  if (in.lossy_cutoff_detected) {
    const int k0 = static_cast<int>(in.hf_cutoff_hz / 1000.0);
    const int k1 = std::min(k0 + 3, static_cast<int>(in.khz_band_rel_db.size()));
    d.above_cutoff_fill_db =
        mean_rel(o.khz_band_rel_db, k0, k1) - mean_rel(in.khz_band_rel_db, k0, k1);
  }
  return d;
}

}  // namespace stemy::genres::trap
