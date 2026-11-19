#include "stemy/genres/trap/trap_mastering_engine.h"

#include "stemy/analysis/analysis_pipeline.h"
#include "stemy/audio/wav_io.h"
#include "stemy/genres/trap/trap_adaptive_engine.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <sstream>

namespace stemy::genres::trap {
namespace {

audio::AudioBuffer slice(const audio::AudioBuffer& src, std::size_t start, std::size_t frames) {
  audio::AudioBuffer out(frames, src.channel_count());
  if (frames > 0) {
    std::memcpy(out.data(), src.data() + start * src.channel_count(),
                frames * src.channel_count() * sizeof(float));
  }
  return out;
}

struct Measured {
  analysis::AnalysisResult analysis;
  TrapMetrics metrics;
};

Status measure(const audio::AudioBuffer& buf, const audio::AudioFormat& fmt,
               const TrapParameters& p, Measured& out) {
  analysis::AnalysisPipeline pipeline;
  if (auto st = pipeline.run(buf, fmt, out.analysis); !st) return st;
  return compute_trap_metrics(buf, fmt.sample_rate, out.analysis, p.lossy_min_step_db,
                              p.lossy_min_depth_db, out.metrics);
}

/// Loudest window (1 s power blocks) of `window_s`, returned as a start frame.
std::size_t loudest_window_start(const audio::AudioBuffer& buf, std::uint32_t sr,
                                 double window_s) {
  const std::size_t blk = sr;
  const std::size_t nblk = buf.frame_count() / blk;
  const std::size_t w = static_cast<std::size_t>(window_s);
  if (nblk <= w || w == 0) return 0;
  std::vector<double> p(nblk, 0.0);
  for (std::size_t b = 0; b < nblk; ++b) {
    double acc = 0.0;
    for (std::size_t i = b * blk; i < (b + 1) * blk; ++i) {
      acc += static_cast<double>(buf.at(i, 0)) * buf.at(i, 0) +
             static_cast<double>(buf.at(i, 1)) * buf.at(i, 1);
    }
    p[b] = acc;
  }
  double sum = 0.0;
  for (std::size_t b = 0; b < w; ++b) sum += p[b];
  double best = sum;
  std::size_t best_b = 0;
  for (std::size_t b = w; b < nblk; ++b) {
    sum += p[b] - p[b - w];
    if (sum > best) {
      best = sum;
      best_b = b - w + 1;
    }
  }
  return best_b * blk;
}

struct RenderResult {
  Measured out;
  TrapRenderTelemetry tel;
  TrapDelta delta;
  std::vector<GateResult> fails;
  audio::AudioBuffer audio;  // only kept for full renders
};

}  // namespace

Status TrapMasteringEngine::process_buffer(audio::AudioBuffer& buffer,
                                           const audio::AudioFormat& format,
                                           const TrapParameters& p,
                                           TrapMasteringStats& stats) const {
  stats = TrapMasteringStats{};
  if (auto st = p.validate(); !st) return st;
  if (auto st = audio::validate_input_audio(buffer, format); !st) return st;
  const std::uint32_t sr = format.sample_rate;

  Measured in_full;
  if (auto st = measure(buffer, format, p, in_full); !st) return st;
  stats.input_analysis = in_full.analysis;
  stats.input_metrics = in_full.metrics;
  stats.classification = classify_trap_source(in_full.metrics, p);

  TrapAdaptiveEngine engine;
  TrapDecision dec;
  if (auto st = engine.decide(in_full.metrics, stats.classification, p, dec); !st) return st;
  stats.initial_decision = dec;

  // ---- Search excerpt (loudest window + pre-roll) ----
  const audio::AudioBuffer dry = buffer;
  const std::size_t preroll = static_cast<std::size_t>(p.search_preroll_s * sr);
  const std::size_t win = static_cast<std::size_t>(p.search_excerpt_s * sr);
  std::size_t ex_start = 0, ex_frames = dry.frame_count(), meas_off = 0;
  if (p.search_excerpt_s > 0.0 && dry.frame_count() > win + preroll + sr) {
    const std::size_t loud = loudest_window_start(dry, sr, p.search_excerpt_s);
    ex_start = loud > preroll ? loud - preroll : 0;
    meas_off = loud - ex_start;
    ex_frames = std::min(dry.frame_count() - ex_start, meas_off + win);
  }
  stats.excerpt_start_s = static_cast<double>(ex_start + meas_off) / sr;
  stats.excerpt_length_s = static_cast<double>(ex_frames - meas_off) / sr;
  const audio::AudioBuffer excerpt = slice(dry, ex_start, ex_frames);
  Measured in_ex;
  if (meas_off == 0 && ex_frames == dry.frame_count()) {
    in_ex = in_full;
  } else if (auto st = measure(slice(excerpt, meas_off, ex_frames - meas_off), format, p, in_ex);
             !st) {
    return st;
  }

  // Protected sources: limiter-only references (excerpt and full), filled below.
  ProtectedReference ref_ex, ref_full;

  auto render = [&](const TrapDecision& d, bool full, RenderResult& r) -> Status {
    audio::AudioBuffer work = full ? dry : excerpt;
    TrapChain chain;
    if (auto st = chain.prepare(sr, d); !st) return st;
    if (auto st = chain.process(work, r.tel); !st) return st;
    const Measured& ref = full ? in_full : in_ex;
    if (full || meas_off == 0) {
      if (auto st = measure(work, format, p, r.out); !st) return st;
    } else if (auto st = measure(slice(work, meas_off, work.frame_count() - meas_off), format, p,
                                 r.out);
               !st) {
      return st;
    }
    r.delta = compare_trap_metrics(ref.metrics, r.out.metrics);
    r.fails = evaluate_trap_gates({ref.metrics, r.out.metrics, r.delta, r.tel,
                                   stats.classification, d, p, full ? &ref_full : &ref_ex});
    if (full) r.audio = std::move(work);
    return Status::Ok();
  };

  if (is_protected_source(stats.classification)) {
    // Least processing that meets the ceiling: Trap limiter + true-peak safety only.
    TrapDecision safety_only = dec;
    safety_only.input_gain_db = 0.0;
    safety_only.low_end.enabled = false;
    // P3: protected reference must never carry adaptive sub-extension shelf.
    safety_only.low_end.shelf_enabled = false;
    safety_only.low_end.shelf_gain_db = 0.0;
    safety_only.dyn808.enabled = false;
    safety_only.harmonics.enabled = false;
    safety_only.glue.enabled = false;
    safety_only.transient.enabled = false;
    for (auto& b : safety_only.tone_eq.bands) b.enabled = false;
    safety_only.presence_cut.enabled = false;
    safety_only.deess.enabled = false;
    safety_only.midsat.enabled = false;
    safety_only.clipper.enabled = false;
    safety_only.clip_level = 0;
    const double allowance = protected_allowance_lu(in_full.metrics.true_peak_dbtp, p);
    for (const bool full : {false, true}) {
      RenderResult rr;
      if (auto st = render(safety_only, full, rr); !st) return st;
      ProtectedReference& ref = full ? ref_full : ref_ex;
      ref.valid = true;
      ref.lufs = rr.out.metrics.lufs_i;
      ref.crest_db = rr.out.metrics.crest_db;
      ref.psr_db = rr.out.metrics.psr_db;
      ref.crest400_p10_db = rr.out.metrics.crest400_p10_db;
      ref.kick_loss_db = rr.delta.kick_rise_loss_db;
      ref.snap_loss_db = rr.delta.snap_rise_loss_db;
      ref.limiter_avg_gr_db = rr.tel.safety.limiter_avg_gr_while_active_db;
      ref.limiter_p95_gr_db = rr.tel.safety.limiter_p95_gr_while_active_db;
      ref.input_headroom_db = p.tp_ceiling_dbtp - in_full.metrics.true_peak_dbtp;
      ref.allowance_lu = allowance;
    }
    stats.reference_excerpt = ref_ex;
    stats.reference_full = ref_full;
    std::ostringstream os;
    os << "protected reference (limiter only): full LUFS " << ref_full.lufs << " (input "
       << in_full.metrics.lufs_i << "), crest " << ref_full.crest_db << ", PSR " << ref_full.psr_db
       << "; allowed " << -p.protected_below_ref_tolerance_lu << ".." << allowance
       << " LU around it (input TP headroom " << ref_full.input_headroom_db << " dB)";
    stats.notes.push_back(os.str());
  }

  auto log = [&](const std::string& phase, const std::string& action, const TrapDecision& d,
                 const RenderResult& r, bool accepted, double ret) {
    TrapCandidateLog c;
    c.index = static_cast<int>(stats.candidates.size());
    c.phase = phase;
    c.action = action;
    c.gain_db = d.input_gain_db;
    c.clip_level = d.clip_level;
    c.dyn808_max_gr_db = d.dyn808.enabled ? d.dyn808.max_gr_db : 0.0;
    c.kick_restore_db = d.transient.kick_restore_db;
    c.snare_restore_db = d.transient.snare_restore_db;
    c.lufs = r.out.metrics.lufs_i;
    c.true_peak_dbtp = r.out.metrics.true_peak_dbtp;
    c.psr_db = r.out.metrics.psr_db;
    c.crest400_p10_db = r.out.metrics.crest400_p10_db;
    c.near_peak_ratio = r.out.metrics.near_peak_frame_ratio;
    c.limiter_max_gr_db = r.tel.safety.limiter_max_gr_db;
    c.limiter_avg_gr_db = r.tel.safety.limiter_avg_gr_while_active_db;
    c.limiter_p95_gr_db = r.tel.safety.limiter_p95_gr_while_active_db;
    c.limiter_pct_gt_6db = r.tel.safety.limiter_pct_time_gr_gt_6db;
    c.loudness_return_per_db = ret;
    c.delta = r.delta;
    c.accepted = accepted;
    for (const auto& f : r.fails) {
      std::ostringstream os;
      os << f.gate << "(" << f.value << " vs " << f.limit << ")";
      c.failures.push_back(os.str());
    }
    stats.candidates.push_back(std::move(c));
  };

  auto is_guard = [](const GateResult& g) { return g.gate == kLoudnessGuardGate; };
  auto only_raise_gain = [&](const std::vector<GateResult>& fails) {
    return !fails.empty() && std::all_of(fails.begin(), fails.end(), is_guard);
  };

  // Protected sources (mastered/clipped): soft gates already failing at the base
  // render are inherent to the source; they become "no worse than base + margin".
  const bool is_protected = is_protected_source(stats.classification);
  std::map<std::string, double> relaxed;
  constexpr double kRelaxMargin = 0.25;
  auto lower_is_worse = [](const std::string& g) {
    return g == "psr_floor" || g == "crest400_p10_floor" || g == "loudness_return";
  };
  auto apply_relax = [&](std::vector<GateResult>& fails) {
    fails.erase(std::remove_if(fails.begin(), fails.end(),
                               [&](const GateResult& f) {
                                 const auto it = relaxed.find(f.gate);
                                 if (f.hard || it == relaxed.end()) return false;
                                 return lower_is_worse(f.gate)
                                            ? f.value >= it->second - kRelaxMargin
                                            : f.value <= it->second + kRelaxMargin;
                               }),
                fails.end());
  };

  std::set<std::string> visited;
  auto key = [](const TrapDecision& d) {
    std::ostringstream os;
    os << d.input_gain_db << '|' << d.clip_level << '|' << d.dyn808.enabled << d.dyn808.max_gr_db
       << '|' << d.dyn808.kick_duck_db << '|' << d.glue.enabled << d.glue.max_gr_db << '|'
       << d.harmonics.amount << '|' << d.midsat.mix << '|' << d.presence_lift_db << '|'
       << d.transient.kick_restore_db << '|' << d.transient.snare_restore_db << '|'
       << d.presence_cut.enabled << d.presence_cut.max_gr_db << '|' << d.deess.enabled
       << d.deess.max_gr_db;
    return os.str();
  };

  // First applicable stage remedy (gates are emitted in priority order) that
  // leads to a state not rendered before; the visited set prevents ping-pong
  // between conflicting remedies (e.g. clipper deeper vs shallower).
  auto pick_remedy = [&](TrapDecision& d, const std::vector<GateResult>& fails,
                         std::string& action) -> bool {
    for (const auto& f : fails) {
      if (f.hard) return false;
      for (Remedy r : f.remedies) {
        if (r == Remedy::StopGain || r == Remedy::RaiseGain) break;
        TrapDecision t = d;
        if (apply_remedy(t, r, p) && !visited.count(key(t))) {
          d = t;
          action = std::string(to_string(r)) + " for " + f.gate;
          return true;
        }
      }
    }
    return false;
  };

  auto gate_names = [](const std::vector<GateResult>& fails) {
    std::string s;
    for (const auto& f : fails) s += (s.empty() ? "" : ",") + f.gate;
    return s;
  };

  int budget = p.search_max_candidates;
  auto render_ex = [&](const TrapDecision& d, RenderResult& out) -> Status {
    visited.insert(key(d));
    --budget;
    return render(d, false, out);
  };

  // ---- 1. Transient calibration: measure chain-induced loss with restore off ----
  RenderResult r;
  {
    TrapDecision cal = dec;
    cal.transient.kick_restore_db = 0.0;
    cal.transient.snare_restore_db = 0.0;
    if (auto st = render_ex(cal, r); !st) return st;
    log("calibration", "restore=0", cal, r, false, 0.0);
    stats.calibration_kick_loss_db = r.delta.kick_rise_loss_db;
    stats.calibration_snap_loss_db = r.delta.snap_rise_loss_db;
    const auto& m = in_ex.metrics;
    dec.kick_restore_cap_db =
        compute_restore_db(1e9, m.kick_rise_p50_db, 0.0, p.kick_restore_max_db,
                           p.kick_strong_rise_lo_db, p.kick_strong_rise_hi_db);
    dec.snare_restore_cap_db =
        compute_restore_db(1e9, m.snap_rise_p50_db, 0.0, p.snare_restore_max_db,
                           p.snare_strong_rise_lo_db, p.snare_strong_rise_hi_db);
    if (dec.transient.enabled) {
      dec.transient.kick_restore_db = compute_restore_db(
          r.delta.kick_rise_loss_db, m.kick_rise_p50_db, p.transient_loss_tolerance_db,
          p.kick_restore_max_db, p.kick_strong_rise_lo_db, p.kick_strong_rise_hi_db);
      dec.transient.snare_restore_db = compute_restore_db(
          r.delta.snap_rise_loss_db, m.snap_rise_p50_db, p.transient_loss_tolerance_db,
          p.snare_restore_max_db, p.snare_strong_rise_lo_db, p.snare_strong_rise_hi_db);
    }
    std::ostringstream os;
    os << "transient calibration: kick_loss=" << r.delta.kick_rise_loss_db
       << " snap_loss=" << r.delta.snap_rise_loss_db << " → kick_restore="
       << dec.transient.kick_restore_db << " (cap " << dec.kick_restore_cap_db
       << ") snare_restore=" << dec.transient.snare_restore_db << " (cap "
       << dec.snare_restore_cap_db << ")";
    stats.notes.push_back(os.str());
  }

  // ---- 2. Base candidate ----
  TrapDecision accepted = dec;
  RenderResult acc_r;
  bool base_ok = false;
  bool guard_unmet = false;
  {
    std::string action = "base";
    for (int attempt = 0; budget > 0; ++attempt) {
      if (auto st = render_ex(accepted, r); !st) return st;
      if (is_protected && attempt == 0) {
        std::string relaxed_names;
        for (const auto& f : r.fails) {
          if (!f.hard && !is_guard(f) && f.gate != kRemasterGate) {
            relaxed[f.gate] = f.value;
            relaxed_names += (relaxed_names.empty() ? "" : ",") + f.gate;
          }
        }
        if (!relaxed_names.empty()) {
          stats.notes.push_back("protected source: gates relative to base (inherent): " +
                                relaxed_names);
        }
      }
      apply_relax(r.fails);
      const bool raise_only = only_raise_gain(r.fails);
      // Guard-only failure: lighten subtractive stages first; accept provisionally
      // (search will add gain) once no stage remedy is left.
      TrapDecision lighter = accepted;
      std::string next_action;
      const bool can_lighten = raise_only && attempt < 2 * p.search_max_backoffs_per_step &&
                               pick_remedy(lighter, r.fails, next_action);
      base_ok = r.fails.empty() || (raise_only && !can_lighten);
      guard_unmet = raise_only;
      log("base", action, accepted, r, base_ok, 0.0);
      if (base_ok) break;
      if (can_lighten) {
        accepted = lighter;
        action = next_action;
        continue;
      }
      if (attempt >= 2 * p.search_max_backoffs_per_step) break;
      if (!pick_remedy(accepted, r.fails, action)) break;
    }
    acc_r = r;
    // Unprotected source whose base still fails: step the gain down (the search
    // floor is a starting point, not a requirement) rather than ship a failure.
    if (!base_ok && !is_protected) {
      for (int k = 0; k < p.full_verify_max_backoffs && budget > 0; ++k) {
        TrapDecision lower = accepted;
        lower.input_gain_db = std::max(0.0, accepted.input_gain_db - p.search_step_db);
        if (lower.input_gain_db >= accepted.input_gain_db - 1e-9) break;
        if (auto st = render_ex(lower, r); !st) return st;
        base_ok = r.fails.empty();
        log("base", "gain-" + std::to_string(p.search_step_db).substr(0, 4), lower, r, base_ok,
            0.0);
        accepted = lower;
        acc_r = r;
        if (base_ok) {
          stats.notes.push_back("base failed at search floor; stepped gain down to " +
                                std::to_string(lower.input_gain_db) + " dB");
          break;
        }
      }
      accepted.base_gain_db = accepted.input_gain_db;
    }
    if (!base_ok) {
      stats.stop_reason = "base_failed:" + gate_names(r.fails);
      stats.notes.push_back("base candidate kept as fallback despite gates: " +
                            gate_names(r.fails));
    }
  }

  // ---- 3. Upward search: gain first, stage back-off on failure ----
  if (base_ok) {
    while (true) {
      if (budget <= 0) {
        stats.stop_reason = "candidate_budget";
        break;
      }
      const double next = accepted.input_gain_db + p.search_step_db;
      if (next > accepted.max_gain_db + 1e-9) {
        stats.stop_reason = guard_unmet ? "max_gain_reached_guard_unmet" : "max_gain_reached";
        break;
      }
      TrapDecision trial = accepted;
      trial.input_gain_db = next;
      std::string action = "gain+" + std::to_string(p.search_step_db).substr(0, 4);
      bool advanced = false;
      std::string stop;
      for (int backoff = 0; budget > 0; ++backoff) {
        if (auto st = render_ex(trial, r); !st) return st;
        apply_relax(r.fails);
        const double dg = trial.input_gain_db - accepted.input_gain_db;
        const double ret = dg > 1e-9 ? (r.out.metrics.lufs_i - acc_r.out.metrics.lufs_i) / dg : 1.0;
        if (!guard_unmet && ret < p.min_loudness_return_per_db) {
          r.fails.push_back({"loudness_return", ret, p.min_loudness_return_per_db, false,
                             {Remedy::StopGain}});
        }
        const bool raise_only = only_raise_gain(r.fails);
        const bool ok = r.fails.empty() || raise_only;
        log("search", action, trial, r, ok, ret);
        if (ok) {
          accepted = trial;
          acc_r = r;
          guard_unmet = raise_only;
          advanced = true;
          break;
        }
        if (backoff >= p.search_max_backoffs_per_step || !pick_remedy(trial, r.fails, action)) {
          stop = "gate:" + gate_names(r.fails);
          break;
        }
      }
      if (!advanced) {
        stats.stop_reason = stop.empty() ? "candidate_budget" : stop;
        break;
      }
    }
  }

  // ---- 4. Full-file render + verification (stage remedies before gain) ----
  RenderResult full;
  for (int k = 0;; ++k) {
    if (auto st = render(accepted, true, full); !st) return st;
    apply_relax(full.fails);
    std::vector<GateResult> blocking;
    for (const auto& f : full.fails) {
      if (!is_guard(f)) blocking.push_back(f);
    }
    const bool hard = std::any_of(blocking.begin(), blocking.end(),
                                  [](const GateResult& g) { return g.hard; });
    log("full_verify", k == 0 ? std::string("final") : stats.notes.back(), accepted, full,
        blocking.empty(), 0.0);
    if (blocking.empty() || k >= p.full_verify_max_backoffs) {
      stats.final_gate_failures = full.fails;
      break;
    }
    std::string action;
    if (!hard && pick_remedy(accepted, blocking, action)) {
      stats.notes.push_back("full_verify: " + action);
    } else if (hard || accepted.input_gain_db > accepted.base_gain_db + 1e-9) {
      accepted.input_gain_db = std::max(accepted.base_gain_db - (hard ? 6.0 : 0.0),
                                        accepted.input_gain_db - p.search_step_db);
      stats.notes.push_back("full_verify: gain-" + std::to_string(p.search_step_db).substr(0, 4));
    } else {
      stats.final_gate_failures = full.fails;
      break;
    }
    ++stats.full_verify_backoffs;
  }

  stats.final_decision = accepted;
  stats.telemetry = full.tel;
  stats.delta = full.delta;
  stats.output_analysis = full.out.analysis;
  stats.output_metrics = full.out.metrics;
  buffer = std::move(full.audio);

  // Hard contract (same as Hip-Hop): measured output true peak ≤ ceiling.
  if (stats.output_analysis.true_peak_dbtp &&
      *stats.output_analysis.true_peak_dbtp > p.tp_ceiling_dbtp + 0.01) {
    std::ostringstream os;
    os << "Trap output true peak " << *stats.output_analysis.true_peak_dbtp
       << " dBTP exceeds ceiling " << p.tp_ceiling_dbtp << " dBTP";
    return Status::Error(os.str());
  }
  return Status::Ok();
}

Status TrapMasteringEngine::process_file(const std::filesystem::path& input,
                                         const std::filesystem::path& output,
                                         const TrapParameters& params, TrapMasteringStats& stats,
                                         bool write_output) const {
  audio::WavReadResult wav;
  if (auto st = audio::read_wav(input, wav); !st) return st;
  if (auto st = process_buffer(wav.buffer, wav.format, params, stats); !st) return st;
  if (write_output) {
    if (auto st = audio::write_wav(output, wav.buffer, wav.format); !st) return st;
  }
  return Status::Ok();
}

}  // namespace stemy::genres::trap
