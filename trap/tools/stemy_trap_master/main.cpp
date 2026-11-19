// Trap diagnostic renderer. Development tool; not a production entry point.
#include "stemy/analysis/analysis_pipeline.h"
#include "stemy/audio/wav_io.h"
#include "stemy/config/trap_config_loader.h"
#include "stemy/genres/trap/trap_chain.h"
#include "stemy/genres/trap/trap_mastering_engine.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

using namespace stemy::genres::trap;
using nlohmann::json;

json metrics_json(const TrapMetrics& m) {
  return {
      {"lufs_i", m.lufs_i}, {"true_peak_dbtp", m.true_peak_dbtp},
      {"sample_peak_dbfs", m.sample_peak_dbfs}, {"rms_dbfs", m.rms_dbfs},
      {"crest_db", m.crest_db}, {"stereo_correlation", m.stereo_correlation},
      {"lf_correlation", m.lf_correlation}, {"st_max_lufs", m.st_max_lufs},
      {"lra_lu", m.lra_lu}, {"psr_db", m.psr_db}, {"plr_db", m.plr_db},
      {"crest400_p10_db", m.crest400_p10_db}, {"crest400_p50_db", m.crest400_p50_db},
      {"crest400_p90_db", m.crest400_p90_db}, {"near_peak_frame_ratio", m.near_peak_frame_ratio},
      {"flat_top_runs", m.flat_top_runs}, {"flat_top_runs_per_min", m.flat_top_runs_per_min},
      {"share_sub_20_45", m.share_sub_20_45}, {"share_808_45_70", m.share_808_45_70},
      {"share_lowbass_70_120", m.share_lowbass_70_120},
      {"share_body_120_250", m.share_body_120_250},
      {"share_lowmid_250_500", m.share_lowmid_250_500}, {"share_mid_500_2k", m.share_mid_500_2k},
      {"share_presence_2k_5k", m.share_presence_2k_5k},
      {"share_highmid_5k_8k", m.share_highmid_5k_8k}, {"share_air_8k_16k", m.share_air_8k_16k},
      {"low_peak_hz", m.low_peak_hz}, {"hf_cutoff_hz", m.hf_cutoff_hz},
      {"share_below_20hz", m.share_below_20hz}, {"dc_offset_dbfs", m.dc_offset_dbfs},
      {"low_crest_db", m.low_crest_db}, {"low_decay_p50_ms", m.low_decay_p50_ms},
      {"low_sustain_ratio", m.low_sustain_ratio}, {"kick_rise_p50_db", m.kick_rise_p50_db},
      {"kick_onsets_per_s", m.kick_onsets_per_s},
      {"kick_sub_coincidence", m.kick_sub_coincidence}, {"sub_env_std_db", m.sub_env_std_db},
      {"snap_rise_p50_db", m.snap_rise_p50_db}, {"snap_onsets_per_s", m.snap_onsets_per_s},
      {"vocal_rel_p50_db", m.vocal_rel_p50_db},
      {"presence_vs_lowmid_p50_db", m.presence_vs_lowmid_p50_db},
      {"presence_share_p95", m.presence_share_p95},
      {"sibilance_share_p95", m.sibilance_share_p95},
      {"presence_rel_vocal_p95", m.presence_rel_vocal_p95},
      {"sibilance_rel_vocal_p95", m.sibilance_rel_vocal_p95},
      {"low_vs_rest_db", m.low_vs_rest_db}, {"lowmid_vs_mids_db", m.lowmid_vs_mids_db}};
}

json delta_json(const TrapDelta& d) {
  return {{"lufs_change", d.lufs_change},
          {"kick_rise_loss_db", d.kick_rise_loss_db},
          {"snap_rise_loss_db", d.snap_rise_loss_db},
          {"low_pumping_db", d.low_pumping_db},
          {"low_crest_change_db", d.low_crest_change_db},
          {"low_energy_change_db", d.low_energy_change_db},
          {"lowmid_growth_db", d.lowmid_growth_db},
          {"presence_growth_db", d.presence_growth_db},
          {"sibilance_growth_db", d.sibilance_growth_db},
          {"vocal_change_db", d.vocal_change_db},
          {"hf_change_db", d.hf_change_db},
          {"above_cutoff_fill_db", d.above_cutoff_fill_db}};
}

json decision_json(const TrapDecision& d) {
  return {{"input_gain_db", d.input_gain_db},
          {"base_gain_db", d.base_gain_db},
          {"max_gain_db", d.max_gain_db},
          {"hpf_hz", d.low_end.highpass_enabled ? d.low_end.highpass_freq_hz : 0.0},
          {"bass_mono", d.low_end.bass_mono_enabled},
          {"adaptive_sub_extension",
           {{"enabled", d.low_end.shelf_enabled},
            {"shelf_gain_db", d.low_end.shelf_gain_db},
            {"shelf_freq_hz", d.low_end.shelf_freq_hz},
            {"shelf_q", d.low_end.shelf_q}}},
          {"dyn808", {{"enabled", d.dyn808.enabled}, {"lo_hz", d.dyn808.lo_hz},
                      {"hi_hz", d.dyn808.hi_hz}, {"threshold_dbfs_src", d.dyn808.threshold_dbfs},
                      {"release_ms", d.dyn808.release_ms}, {"max_gr_db", d.dyn808.max_gr_db},
                      {"kick_duck_db", d.dyn808.kick_duck_db}}},
          {"harmonics_amount", d.harmonics.amount},
          {"glue", {{"enabled", d.glue.enabled}, {"max_gr_db", d.glue.max_gr_db}}},
          {"kick_restore_db", d.transient.kick_restore_db},
          {"snare_restore_db", d.transient.snare_restore_db},
          {"kick_restore_cap_db", d.kick_restore_cap_db},
          {"snare_restore_cap_db", d.snare_restore_cap_db},
          {"presence_lift_db", d.presence_lift_db},
          {"presence_cut_max_db", d.presence_cut.enabled ? d.presence_cut.max_gr_db : 0.0},
          {"deess_max_db", d.deess.enabled ? d.deess.max_gr_db : 0.0},
          {"air_gain_db", d.air_gain_db},
          {"midsat_mix", d.midsat.enabled ? d.midsat.mix : 0.0},
          {"midsat_protect_hz", d.midsat.protect_hz},
          {"clip_level", d.clip_level},
          {"clip_max_level", d.clip_max_level},
          {"clip_ceiling_dbfs", d.clipper.enabled ? d.clipper.ceiling_dbfs : 0.0},
          {"limiter_ceiling_dbfs", d.limiter.ceiling_dbfs},
          {"limiter_release_ms", d.limiter.release_ms},
          {"clip_true_peak_aware", d.clipper.true_peak_aware},
          {"notes", d.notes}};
}

/// Scores any input/output pair with the Trap metrics (diagnostics only).
int measure_pair(const std::string& in_path, const std::string& out_path) {
  const TrapParameters p = TrapParameters::make_dev_defaults();
  stemy::audio::WavReadResult a, b;
  if (!stemy::audio::read_wav(in_path, a) || !stemy::audio::read_wav(out_path, b)) {
    std::cerr << "measure-pair: failed to read input/output\n";
    return 1;
  }
  const std::size_t n = std::min(a.buffer.frame_count(), b.buffer.frame_count());
  // AudioBuffer::resize zero-fills, so trim by copying the common prefix.
  for (auto* x : {&a, &b}) {
    stemy::audio::AudioBuffer t(n, 2);
    std::copy(x->buffer.data(), x->buffer.data() + 2 * n, t.data());
    x->buffer = std::move(t);
  }
  TrapMetrics mi, mo;
  for (auto* x : {&a, &b}) {
    stemy::analysis::AnalysisResult r;
    if (!stemy::analysis::AnalysisPipeline{}.run(x->buffer, x->format, r)) return 1;
    auto& m = (x == &a) ? mi : mo;
    if (!compute_trap_metrics(x->buffer, x->format.sample_rate, r, p.lossy_min_step_db,
                              p.lossy_min_depth_db, m)) {
      return 1;
    }
  }
  const auto c = classify_trap_source(mi, p);
  json j = {{"state", to_string(c.state)}, {"input_metrics", metrics_json(mi)},
            {"output_metrics", metrics_json(mo)}, {"delta", delta_json(compare_trap_metrics(mi, mo))}};
  std::cout << j.dump(2) << "\n";
  return 0;
}

}  // namespace

/// Re-render final decision with stage taps; writes per-stage peak metrics at
/// client timestamp regions and optional short excerpt WAVs (diagnostic only).
int dump_stage_taps(const std::string& in_path, const TrapDecision& dec,
                    const std::filesystem::path& out_dir, bool write_excerpts) {
  namespace fs = std::filesystem;
  stemy::audio::WavReadResult wav;
  if (!stemy::audio::read_wav(in_path, wav)) {
    std::cerr << "stage-taps: failed to read input\n";
    return 1;
  }
  const auto& fmt = wav.format;
  const std::uint32_t sr = fmt.sample_rate;
  const std::size_t n = wav.buffer.frame_count();
  std::vector<float> mid_in(n);
  for (std::size_t i = 0; i < n; ++i) {
    mid_in[i] = 0.5f * (wav.buffer.at(i, 0) + wav.buffer.at(i, 1));
  }
  const double gain_lin = std::pow(10.0, dec.input_gain_db / 20.0);

  struct Region {
    const char* label;
    double t0;
    double t1;
  };
  // Vance kick-punch review stamps (2026-10-16): locate peak in each window.
  const Region regions[] = {{"0_31", 30.0, 32.5},   {"1_41", 100.0, 102.0},
                            {"1_47", 106.0, 108.5}, {"2_15", 134.0, 136.5},
                            {"2_28", 147.0, 149.5}};

  auto short_peak_db = [&](const float* mid, std::size_t frames, double t) {
    const long i0 = std::max(0L, std::lround((t - 0.005) * sr));
    const long i1 = std::min(static_cast<long>(frames), std::lround((t + 0.015) * sr));
    float pk = 0.0f;
    for (long i = i0; i < i1; ++i) pk = std::max(pk, std::fabs(mid[i]));
    return pk > 0.0f ? 20.0 * std::log10(pk) : -120.0;
  };
  auto crest_db = [&](const float* mid, std::size_t frames, double t) {
    const long i0 = std::max(0L, std::lround((t - 0.005) * sr));
    const long i1 = std::min(static_cast<long>(frames), std::lround((t + 0.040) * sr));
    double pk = 0.0, acc = 0.0;
    std::size_t c = 0;
    for (long i = i0; i < i1; ++i) {
      const double a = std::fabs(mid[i]);
      pk = std::max(pk, a);
      acc += a * a;
      ++c;
    }
    if (!c || pk <= 0.0) return 0.0;
    const double rms = std::sqrt(acc / static_cast<double>(c));
    return 20.0 * std::log10(pk / std::max(rms, 1e-12));
  };
  // Pick strongest fullband peak instant in the region on the gain-scaled premaster.
  auto pick_t = [&](double t0, double t1) {
    const long i0 = std::max(0L, std::lround(t0 * sr));
    const long i1 = std::min(static_cast<long>(n), std::lround(t1 * sr));
    float best = -1.0f;
    long best_i = i0;
    // 2 ms hop local max of |mid|
    const long hop = std::max(1L, std::lround(0.002 * sr));
    for (long i = i0; i + hop < i1; i += hop) {
      float pk = 0.0f;
      for (long j = i; j < i + hop; ++j) pk = std::max(pk, std::fabs(mid_in[static_cast<std::size_t>(j)]));
      if (pk > best) {
        best = pk;
        best_i = i + hop / 2;
      }
    }
    return static_cast<double>(best_i) / sr;
  };

  std::vector<double> region_t;
  region_t.reserve(5);
  for (const auto& r : regions) region_t.push_back(pick_t(r.t0, r.t1));

  json stages = json::array();
  const fs::path tap_dir = out_dir / "stage_taps";
  fs::create_directories(tap_dir);

  TrapStageTapFn tap = [&](const char* name, const stemy::audio::AudioBuffer& buf) {
    std::vector<float> mid(buf.frame_count());
    for (std::size_t i = 0; i < buf.frame_count(); ++i) {
      mid[i] = 0.5f * (buf.at(i, 0) + buf.at(i, 1));
    }
    // Stages after gain are at processing level; compare to gain-scaled premaster.
    const bool post_gain = std::string(name) != "00_input";
    json row = {{"stage", name}, {"regions", json::array()}};
    for (std::size_t ri = 0; ri < 5; ++ri) {
      const double t = region_t[ri];
      const double pk_stage = short_peak_db(mid.data(), mid.size(), t);
      const double pk_ref =
          short_peak_db(mid_in.data(), mid_in.size(), t) + (post_gain ? dec.input_gain_db : 0.0);
      const double crest_s = crest_db(mid.data(), mid.size(), t);
      const double crest_r = crest_db(mid_in.data(), mid_in.size(), t);
      row["regions"].push_back({{"label", regions[ri].label},
                                {"t_s", t},
                                {"peak_dbfs", pk_stage},
                                {"ref_peak_gain_aligned_dbfs", pk_ref},
                                {"peak_loss_vs_ref_db", pk_ref - pk_stage},
                                {"crest40_db", crest_s},
                                {"crest40_ref_db", crest_r},
                                {"crest_drop_db", crest_r - crest_s}});
      if (write_excerpts) {
        const long pad = std::lround(0.35 * sr);
        const long c = std::lround(t * sr);
        const long a = std::max(0L, c - pad);
        const long b = std::min(static_cast<long>(buf.frame_count()), c + pad);
        stemy::audio::AudioBuffer ex(static_cast<std::size_t>(b - a), 2);
        for (long i = a; i < b; ++i) {
          ex.at(static_cast<std::size_t>(i - a), 0) = buf.at(static_cast<std::size_t>(i), 0);
          ex.at(static_cast<std::size_t>(i - a), 1) = buf.at(static_cast<std::size_t>(i), 1);
        }
        const fs::path p =
            tap_dir / (std::string(name) + "__" + regions[ri].label + ".wav");
        if (auto st = stemy::audio::write_wav(p, ex, fmt); !st) {
          std::cerr << "stage-tap excerpt write failed: " << st.message() << "\n";
        }
      }
    }
    stages.push_back(std::move(row));
    std::cout << "stage-tap " << name << "\n";
  };

  TrapChain chain;
  TrapRenderTelemetry tel;
  if (auto st = chain.prepare(sr, dec); !st) {
    std::cerr << st.message() << "\n";
    return 1;
  }
  if (auto st = chain.process(wav.buffer, tel, &tap); !st) {
    std::cerr << st.message() << "\n";
    return 1;
  }

  // Stage-to-stage peak-loss attribution (same t, processing level).
  json attribution = json::array();
  for (std::size_t ri = 0; ri < 5; ++ri) {
    json steps = json::array();
    double prev_loss = 0.0;
    std::string prev_stage;
    for (const auto& row : stages) {
      const auto& reg = row["regions"][ri];
      const double loss = reg["peak_loss_vs_ref_db"].get<double>();
      if (!prev_stage.empty()) {
        steps.push_back({{"from", prev_stage},
                         {"to", row["stage"]},
                         {"delta_peak_loss_db", loss - prev_loss},
                         {"peak_loss_after_db", loss}});
      }
      prev_loss = loss;
      prev_stage = row["stage"].get<std::string>();
    }
    attribution.push_back({{"label", regions[ri].label},
                           {"t_s", region_t[ri]},
                           {"steps", steps}});
  }

  json out = {{"input", in_path},
              {"input_gain_db", dec.input_gain_db},
              {"clip_level", dec.clip_level},
              {"clip_ceiling_dbfs", dec.clipper.enabled ? dec.clipper.ceiling_dbfs : 0.0},
              {"clip_true_peak_aware", dec.clipper.true_peak_aware},
              {"kick_duck_db", dec.dyn808.kick_duck_db},
              {"kick_duck_enabled", dec.dyn808.kick_duck_enabled},
              {"dyn808_max_gr_db", tel.dyn808.max_gr_db},
              {"kick_duck_max_db", tel.dyn808.max_duck_db},
              {"clip_pct_samples_shaped", tel.clipper.pct_samples_shaped},
              {"clip_pct_tp_shaped", tel.clipper.pct_samples_tp_shaped},
              {"limiter_max_gr_db", tel.safety.limiter_max_gr_db},
              {"limiter_avg_gr_db", tel.safety.limiter_avg_gr_while_active_db},
              {"gain_lin", gain_lin},
              {"stages", stages},
              {"attribution", attribution}};
  std::ofstream(tap_dir / "stage_tap_metrics.json") << out.dump(2);
  std::cout << "wrote " << (tap_dir / "stage_tap_metrics.json") << "\n";
  return 0;
}

int main(int argc, char** argv) {
  if (argc == 4 && std::string(argv[1]) == "--measure-pair") return measure_pair(argv[2], argv[3]);
  if (argc < 3) {
    std::cerr << "Usage: stemy_trap_master <in.wav> <out.wav> [--config trap.json]"
                 " [--report-json report.json] [--dump-stage-taps DIR] [--stage-tap-excerpts]\n";
    return 2;
  }
  std::string config, report, taps_dir;
  bool tap_excerpts = false;
  for (int i = 3; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--config" && i + 1 < argc) {
      config = argv[++i];
    } else if (a == "--report-json" && i + 1 < argc) {
      report = argv[++i];
    } else if (a == "--dump-stage-taps" && i + 1 < argc) {
      taps_dir = argv[++i];
    } else if (a == "--stage-tap-excerpts") {
      tap_excerpts = true;
    } else {
      std::cerr << "Unknown arg: " << a << "\n";
      return 2;
    }
  }
  TrapParameters params = TrapParameters::make_dev_defaults();
  if (!config.empty()) {
    if (auto st = stemy::config::load_trap_config(config, params); !st) {
      std::cerr << st.message() << "\n";
      return 1;
    }
  }
  TrapMasteringEngine engine;
  TrapMasteringStats s;
  if (auto st = engine.process_file(argv[1], argv[2], params, s); !st) {
    std::cerr << "Trap mastering failed: " << st.message() << "\n";
    return 1;
  }
  const auto& c = s.classification;
  const auto& sf = s.telemetry.safety;
  std::cout << "state=" << to_string(c.state) << " 808=" << to_string(c.band_808)
            << " sustain=" << to_string(c.sustain) << " vocal=" << to_string(c.vocal_tone)
            << (c.lossy ? " lossy" : "") << "\n"
            << "gain=" << s.final_decision.input_gain_db << " dB clip_level="
            << s.final_decision.clip_level << " LUFS " << s.input_metrics.lufs_i << " -> "
            << s.output_metrics.lufs_i << " TP " << s.output_metrics.true_peak_dbtp
            << " stop=" << s.stop_reason << "\n";

  if (!report.empty()) {
    json j;
    j["input"] = argv[1];
    j["config_version"] = params.version;
    j["classification"] = {{"state", to_string(c.state)},
                           {"band_808", to_string(c.band_808)},
                           {"sustain", to_string(c.sustain)},
                           {"vocal_tone", to_string(c.vocal_tone)},
                           {"lossy", c.lossy},
                           {"usable_bandwidth_hz", c.usable_bandwidth_hz},
                           {"kick_808_overlap_high", c.kick_808_overlap_high},
                           {"wide_low_end", c.wide_low_end},
                           {"deep_sub_fraction", c.deep_sub_fraction},
                           {"reasons", c.reasons}};
    j["input_metrics"] = metrics_json(s.input_metrics);
    j["output_metrics"] = metrics_json(s.output_metrics);
    j["delta"] = delta_json(s.delta);
    j["initial_decision"] = decision_json(s.initial_decision);
    j["final_decision"] = decision_json(s.final_decision);
    j["stop_reason"] = s.stop_reason;
    j["excerpt"] = {{"start_s", s.excerpt_start_s}, {"length_s", s.excerpt_length_s}};
    j["calibration"] = {{"kick_loss_db", s.calibration_kick_loss_db},
                        {"snap_loss_db", s.calibration_snap_loss_db}};
    j["full_verify_backoffs"] = s.full_verify_backoffs;
    auto ref_json = [](const ProtectedReference& r) {
      return json{{"valid", r.valid}, {"lufs", r.lufs}, {"crest_db", r.crest_db},
                  {"psr_db", r.psr_db}, {"crest400_p10_db", r.crest400_p10_db},
                  {"kick_loss_db", r.kick_loss_db}, {"snap_loss_db", r.snap_loss_db},
                  {"limiter_avg_gr_db", r.limiter_avg_gr_db},
                  {"limiter_p95_gr_db", r.limiter_p95_gr_db},
                  {"input_headroom_db", r.input_headroom_db}, {"allowance_lu", r.allowance_lu}};
    };
    j["protected_reference_full"] = ref_json(s.reference_full);
    j["protected_reference_excerpt"] = ref_json(s.reference_excerpt);
    json fails = json::array();
    for (const auto& f : s.final_gate_failures) {
      fails.push_back({{"gate", f.gate}, {"value", f.value}, {"limit", f.limit}});
    }
    j["final_gate_failures"] = fails;
    const auto& t = s.telemetry;
    // P3: every report exposes shelf amount + dyn808 GR + kick-duck max together.
    j["telemetry"] = {
        {"adaptive_sub_extension_enabled", s.final_decision.low_end.shelf_enabled},
        {"adaptive_sub_extension_db", s.final_decision.low_end.shelf_gain_db},
        {"adaptive_sub_extension_hz", s.final_decision.low_end.shelf_freq_hz},
        {"dyn808_max_gr_db", t.dyn808.max_gr_db},
        {"dyn808_avg_gr_active_db", t.dyn808.avg_gr_active_db},
        {"dyn808_pct_active", t.dyn808.pct_active},
        {"kick_duck_max_db", t.dyn808.max_duck_db},
        {"kick_duck_enabled", s.final_decision.dyn808.kick_duck_enabled},
        {"dyn808_makeup_db", t.dyn808.makeup_db},
        {"sub_sustain_duck_max_db", t.sub_sustain_duck.max_duck_db},
        {"sub_sustain_duck_avg_db", t.sub_sustain_duck.avg_duck_active_db},
        {"sub_sustain_duck_pct_active", t.sub_sustain_duck.pct_active},
        {"sub_sustain_duck_enabled", s.final_decision.sub_sustain_duck.enabled},
        {"harmonics_added_rel_db", t.harmonics.added_rms_rel_db},
        {"glue_max_gr_db", t.glue.max_gr_db},
        {"glue_avg_gr_active_db", t.glue.avg_gr_active_db},
        {"presence_cut_max_db", t.presence_cut.max_gr_db},
        {"deess_max_db", t.deess.max_gr_db},
        {"kick_boost_max_db", t.kick_boost_max_db},
        {"snare_boost_max_db", t.snare_boost_max_db},
        {"clip_pct_samples_shaped", t.clipper.pct_samples_shaped},
        {"clip_peak_before_dbfs", t.clipper.peak_before_dbfs},
        {"clip_peak_after_dbfs", t.clipper.peak_after_dbfs},
        {"clip_tp_after_clip_dbtp", t.clipper.tp_after_clip_dbtp},
        {"clip_tp_after_dbtp", t.clipper.tp_after_dbtp},
        {"clip_pct_tp_shaped", t.clipper.pct_samples_tp_shaped},
        {"limiter_max_gr_db", sf.limiter_max_gr_db},
        {"limiter_avg_gr_db", sf.limiter_avg_gr_while_active_db},
        {"limiter_p95_gr_db", sf.limiter_p95_gr_while_active_db},
        {"limiter_pct_gt_1db", sf.limiter_pct_time_gr_gt_1db},
        {"limiter_pct_gt_3db", sf.limiter_pct_time_gr_gt_3db},
        {"limiter_pct_gt_6db", sf.limiter_pct_time_gr_gt_6db},
        {"limiter_pct_active", sf.limiter_pct_time_active},
        {"tp_safety_applied", sf.true_peak_safety_applied},
        {"tp_safety_scale", sf.true_peak_safety_scale},
        {"clipped_samples", sf.clipped_sample_count},
        {"balance_in_db", t.input_balance_db},
        {"balance_out_db", t.output_balance_db}};
    json cands = json::array();
    for (const auto& k : s.candidates) {
      cands.push_back({{"i", k.index}, {"phase", k.phase}, {"action", k.action},
                       {"gain_db", k.gain_db}, {"clip_level", k.clip_level},
                       {"dyn808_max_gr_db", k.dyn808_max_gr_db},
                       {"kick_restore_db", k.kick_restore_db},
                       {"snare_restore_db", k.snare_restore_db}, {"lufs", k.lufs},
                       {"tp", k.true_peak_dbtp}, {"psr", k.psr_db},
                       {"crest400_p10", k.crest400_p10_db}, {"near_peak", k.near_peak_ratio},
                       {"lim_max", k.limiter_max_gr_db}, {"lim_avg", k.limiter_avg_gr_db},
                       {"lim_p95", k.limiter_p95_gr_db}, {"lim_gt6", k.limiter_pct_gt_6db},
                       {"return_per_db", k.loudness_return_per_db},
                       {"delta", delta_json(k.delta)}, {"accepted", k.accepted},
                       {"failures", k.failures}});
    }
    j["candidates"] = cands;
    j["notes"] = s.notes;
    std::ofstream(report) << j.dump(2);
  }
  if (!taps_dir.empty()) {
    if (dump_stage_taps(argv[1], s.final_decision, taps_dir, tap_excerpts) != 0) return 1;
  }
  return 0;
}
