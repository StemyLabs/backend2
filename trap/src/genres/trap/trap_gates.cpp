#include "stemy/genres/trap/trap_gates.h"

#include "stemy/genres/trap/trap_adaptive_engine.h"

#include <algorithm>
#include <cmath>

namespace stemy::genres::trap {

const char* to_string(Remedy r) {
  switch (r) {
    case Remedy::ClipperDeeper: return "clipper_deeper";
    case Remedy::ClipperShallower: return "clipper_shallower";
    case Remedy::KickRestoreUp: return "kick_restore_up";
    case Remedy::SnareRestoreUp: return "snare_restore_up";
    case Remedy::Dyn808Down: return "dyn808_down";
    case Remedy::KickDuckOff: return "kick_duck_off";
    case Remedy::GlueDown: return "glue_down";
    case Remedy::HarmonicsDown: return "harmonics_down";
    case Remedy::MidSatDown: return "midsat_down";
    case Remedy::PresenceLiftDown: return "presence_lift_down";
    case Remedy::VocalControlDown: return "vocal_control_down";
    case Remedy::RaiseGain: return "raise_gain";
    case Remedy::StopGain: return "stop_gain";
  }
  return "unknown";
}

bool is_protected_source(const TrapClassification& c) {
  return c.state == SourceState::MasteredLimited || c.state == SourceState::Clipped || c.lossy;
}

double protected_allowance_lu(double input_true_peak_dbtp, const TrapParameters& p) {
  const double headroom = p.tp_ceiling_dbtp - input_true_peak_dbtp;
  const double credit =
      std::clamp(headroom - p.protected_headroom_margin_db, 0.0, p.mastered_max_extra_db);
  return p.protected_above_ref_allowance_lu + credit;
}

std::vector<GateResult> evaluate_trap_gates(const GateContext& c) {
  std::vector<GateResult> fails;
  const auto& p = c.p;
  const auto& s = c.tel.safety;
  const auto& d = c.delta;
  using R = Remedy;
  auto fail = [&](const char* gate, double value, double limit, std::vector<Remedy> rem,
                  bool hard = false) {
    fails.push_back({gate, value, limit, hard, std::move(rem)});
  };
  const bool is_protected = is_protected_source(c.cls);

  // ---- Hard safety ----
  if (s.had_nan_inf || s.nan_inf_count > 0) fail("nan_inf", 1, 0, {R::StopGain}, true);
  if (s.had_clipping || s.clipped_sample_count > 0) {
    fail("clipping", static_cast<double>(s.clipped_sample_count), 0, {R::StopGain}, true);
  }
  if (c.out.true_peak_dbtp > p.tp_ceiling_dbtp + 0.02) {
    fail("true_peak", c.out.true_peak_dbtp, p.tp_ceiling_dbtp, {R::StopGain}, true);
  }
  if (s.true_peak_safety_applied) {
    const double corr = -20.0 * std::log10(std::max(1e-9f, s.true_peak_safety_scale));
    if (corr > p.gate_tp_safety_max_correction_db) {
      fail("tp_safety_correction", corr, p.gate_tp_safety_max_correction_db, {R::StopGain}, true);
    }
  }
  const double bal = std::fabs(c.tel.output_balance_db - c.tel.input_balance_db);
  if (bal > p.gate_max_channel_balance_change_db) {
    fail("channel_balance", bal, p.gate_max_channel_balance_change_db, {R::StopGain}, true);
  }

  // ---- Limiter stress: density should come from earlier stages ----
  // Default: deepen clipper first (moves peak work earlier). Experimental
  // search_local_transient_aware: StopGain only — keeps shallower clip so local
  // kick crest is not destroyed by ClipperDeeper (Phase 3D R8). Hard TP / safety
  // gates and numeric lim thresholds are unchanged.
  const std::vector<Remedy> lim =
      p.search_local_transient_aware ? std::vector<Remedy>{R::StopGain}
                                     : std::vector<Remedy>{R::ClipperDeeper, R::StopGain};
  if (s.limiter_max_gr_db > p.gate_limiter_max_gr_db) {
    fail("limiter_max_gr", s.limiter_max_gr_db, p.gate_limiter_max_gr_db, lim);
  }
  if (s.limiter_avg_gr_while_active_db > p.gate_limiter_avg_gr_db) {
    fail("limiter_avg_gr", s.limiter_avg_gr_while_active_db, p.gate_limiter_avg_gr_db, lim);
  }
  if (s.limiter_p95_gr_while_active_db > p.gate_limiter_p95_gr_db) {
    fail("limiter_p95_gr", s.limiter_p95_gr_while_active_db, p.gate_limiter_p95_gr_db, lim);
  }
  if (s.limiter_pct_time_gr_gt_6db > p.gate_limiter_pct_gt_6db) {
    fail("limiter_pct_gt_6db", s.limiter_pct_time_gr_gt_6db, p.gate_limiter_pct_gt_6db, lim);
  }

  // ---- Density floors (input-aware for protected sources) ----
  {
    // Input peaks above the ceiling must come down; that PSR is not preserved.
    const double in_eff_psr =
        std::min(c.in.true_peak_dbtp, p.tp_ceiling_dbtp) - c.in.st_max_lufs;
    const double floor = is_protected
                             ? std::min(p.gate_psr_floor_db,
                                        in_eff_psr - p.gate_psr_max_drop_protected_db)
                             : p.gate_psr_floor_db;
    if (c.out.psr_db < floor) {
      fail("psr_floor", c.out.psr_db, floor, {R::ClipperShallower, R::GlueDown, R::StopGain});
    }
    const double overshoot = std::max(0.0, c.in.sample_peak_dbfs - p.tp_ceiling_dbtp);
    const double in_floor =
        c.in.crest400_p10_db - p.gate_crest400_p10_max_drop_db - overshoot;
    const double cfloor = is_protected ? std::min(p.gate_crest400_p10_floor_db, in_floor)
                                       : std::max(p.gate_crest400_p10_floor_db, in_floor);
    if (c.out.crest400_p10_db < cfloor) {
      fail("crest400_p10_floor", c.out.crest400_p10_db, cfloor,
           {R::ClipperShallower, R::GlueDown, R::Dyn808Down, R::StopGain});
    }
  }

  // ---- Punch ----
  if (d.kick_pairs >= 3 && d.kick_rise_loss_db > p.gate_kick_rise_max_loss_db) {
    // Kick punch (10 ms envelope rise) is lost mainly to limiter ducking of the
    // whole kick+808 envelope; clipping only shaves waveform peaks. So a deeper
    // clipper (less limiter GR) is preferred over a shallower one here.
    // Note: this global metric does not capture local crest collapse at the
    // TP-hold (see Phase 3C kick-punch reports). Experimental
    // search_local_transient_aware omits ClipperDeeper so global kick_rise
    // cannot force deepen (R8).
    const std::vector<Remedy> kick_rem =
        p.search_local_transient_aware
            ? std::vector<Remedy>{R::KickRestoreUp, R::Dyn808Down, R::StopGain}
            : std::vector<Remedy>{R::KickRestoreUp, R::ClipperDeeper, R::Dyn808Down,
                                  R::StopGain};
    fail("kick_rise_loss", d.kick_rise_loss_db, p.gate_kick_rise_max_loss_db, kick_rem);
  }
  if (d.snap_pairs >= 3 && d.snap_rise_loss_db > p.gate_snap_rise_max_loss_db) {
    fail("snap_rise_loss", d.snap_rise_loss_db, p.gate_snap_rise_max_loss_db,
         {R::SnareRestoreUp, R::ClipperShallower, R::GlueDown, R::StopGain});
  }

  // ---- Low end ----
  if (d.low_crest_change_db < -p.gate_low_crest_max_drop_db) {
    fail("low_crest_drop", -d.low_crest_change_db, p.gate_low_crest_max_drop_db,
         {R::Dyn808Down, R::ClipperShallower, R::StopGain});
  }
  if (d.low_pumping_db > p.gate_low_pumping_max_db) {
    fail("low_pumping", d.low_pumping_db, p.gate_low_pumping_max_db,
         {R::Dyn808Down, R::KickDuckOff, R::GlueDown, R::ClipperShallower, R::StopGain});
  }
  if (d.low_energy_change_db < -p.gate_low_energy_max_loss_db) {
    fail("low_energy_loss", -d.low_energy_change_db, p.gate_low_energy_max_loss_db,
         {R::Dyn808Down, R::StopGain});
  }
  if (d.lowmid_growth_db > p.gate_lowmid_max_growth_db) {
    fail("lowmid_growth", d.lowmid_growth_db, p.gate_lowmid_max_growth_db,
         {R::HarmonicsDown, R::MidSatDown, R::StopGain});
  }

  // ---- Vocal / top end ----
  if (d.presence_growth_db > c.dec.presence_lift_db + p.gate_presence_max_growth_db) {
    fail("presence_growth", d.presence_growth_db,
         c.dec.presence_lift_db + p.gate_presence_max_growth_db,
         {R::PresenceLiftDown, R::MidSatDown, R::ClipperShallower, R::StopGain});
  }
  if (d.sibilance_growth_db > c.dec.air_gain_db + p.gate_sibilance_max_growth_db) {
    fail("sibilance_growth", d.sibilance_growth_db,
         c.dec.air_gain_db + p.gate_sibilance_max_growth_db,
         {R::MidSatDown, R::ClipperShallower, R::PresenceLiftDown, R::StopGain});
  }
  if (d.vocal_change_db < -p.gate_vocal_max_loss_db) {
    fail("vocal_loss", -d.vocal_change_db, p.gate_vocal_max_loss_db,
         {R::ClipperShallower, R::GlueDown, R::StopGain});
  }
  if (d.hf_change_db > c.dec.air_gain_db + p.gate_hf_max_excess_db) {
    fail("hf_distortion", d.hf_change_db, c.dec.air_gain_db + p.gate_hf_max_excess_db,
         {R::MidSatDown, R::ClipperShallower, R::StopGain});
  }
  if (c.cls.lossy && d.above_cutoff_fill_db > p.gate_above_cutoff_max_fill_db) {
    fail("above_cutoff_fill", d.above_cutoff_fill_db, p.gate_above_cutoff_max_fill_db,
         {R::MidSatDown, R::ClipperShallower, R::StopGain});
  }

  // ---- Protected sources: judged against the limiter-only reference ----
  if (is_protected && c.ref && c.ref->valid) {
    const auto& ref = *c.ref;
    // Not quieter than the least-processing reference (beyond tolerance) …
    if (c.out.lufs_i < ref.lufs - p.protected_below_ref_tolerance_lu) {
      fail(kLoudnessGuardGate, ref.lufs - c.out.lufs_i, p.protected_below_ref_tolerance_lu,
           {R::VocalControlDown, R::Dyn808Down, R::RaiseGain});
    }
    // … and not re-mastered: louder than the reference only by the allowance.
    if (c.out.lufs_i > ref.lufs + ref.allowance_lu) {
      fail(kRemasterGate, c.out.lufs_i - ref.lufs, ref.allowance_lu,
           {R::PresenceLiftDown, R::MidSatDown, R::ClipperShallower, R::StopGain});
    }
    const std::vector<Remedy> shape = {R::ClipperShallower, R::GlueDown, R::Dyn808Down,
                                       R::StopGain};
    if (ref.crest_db - c.out.crest_db > p.protected_max_crest_loss_db) {
      fail("protected_crest_loss", ref.crest_db - c.out.crest_db, p.protected_max_crest_loss_db,
           shape);
    }
    if (ref.psr_db - c.out.psr_db > p.protected_max_psr_loss_db) {
      fail("protected_psr_loss", ref.psr_db - c.out.psr_db, p.protected_max_psr_loss_db, shape);
    }
    if (ref.crest400_p10_db - c.out.crest400_p10_db > p.protected_max_crest400_p10_loss_db) {
      fail("protected_density_loss", ref.crest400_p10_db - c.out.crest400_p10_db,
           p.protected_max_crest400_p10_loss_db, shape);
    }
    if (d.kick_pairs >= 3 &&
        d.kick_rise_loss_db > ref.kick_loss_db + p.protected_max_transient_extra_loss_db) {
      fail("protected_kick_loss", d.kick_rise_loss_db,
           ref.kick_loss_db + p.protected_max_transient_extra_loss_db,
           {R::ClipperShallower, R::Dyn808Down, R::StopGain});
    }
    if (d.snap_pairs >= 3 &&
        d.snap_rise_loss_db > ref.snap_loss_db + p.protected_max_transient_extra_loss_db) {
      fail("protected_snap_loss", d.snap_rise_loss_db,
           ref.snap_loss_db + p.protected_max_transient_extra_loss_db,
           {R::ClipperShallower, R::MidSatDown, R::StopGain});
    }
    if (s.limiter_avg_gr_while_active_db >
            ref.limiter_avg_gr_db + p.protected_max_limiter_avg_extra_db ||
        s.limiter_p95_gr_while_active_db >
            ref.limiter_p95_gr_db + p.protected_max_limiter_p95_extra_db) {
      fail("protected_limiter_gr", s.limiter_avg_gr_while_active_db,
           ref.limiter_avg_gr_db + p.protected_max_limiter_avg_extra_db, {R::StopGain});
    }
  } else if (is_protected && d.lufs_change < -p.mastered_max_loudness_loss_lu) {
    // Fallback without a reference: fixed loss limit.
    fail(kLoudnessGuardGate, -d.lufs_change, p.mastered_max_loudness_loss_lu,
         {R::VocalControlDown, R::Dyn808Down, R::RaiseGain});
  }
  return fails;
}

bool apply_remedy(TrapDecision& d, Remedy r, const TrapParameters& p) {
  switch (r) {
    case Remedy::ClipperDeeper:
      if (d.clip_level >= d.clip_max_level) return false;
      apply_clip_level(d, d.clip_level + 1, p);
      return true;
    case Remedy::ClipperShallower:
      if (d.clip_level <= 0) return false;
      apply_clip_level(d, d.clip_level - 1, p);
      return true;
    case Remedy::KickRestoreUp:
      if (!d.transient.enabled || d.transient.kick_restore_db >= d.kick_restore_cap_db - 1e-9) {
        return false;
      }
      d.transient.kick_restore_db =
          std::min(d.kick_restore_cap_db, d.transient.kick_restore_db + p.restore_step_db);
      return true;
    case Remedy::SnareRestoreUp:
      if (!d.transient.enabled ||
          d.transient.snare_restore_db >= d.snare_restore_cap_db - 1e-9) {
        return false;
      }
      d.transient.snare_restore_db =
          std::min(d.snare_restore_cap_db, d.transient.snare_restore_db + p.restore_step_db);
      return true;
    case Remedy::Dyn808Down:
      if (!d.dyn808.enabled) return false;
      d.dyn808.max_gr_db *= 0.6;
      d.dyn808.kick_duck_db *= 0.6;
      if (d.dyn808.max_gr_db < 0.3) {
        d.dyn808.enabled = false;
        d.dyn808.max_gr_db = 0.0;
        d.dyn808.kick_duck_enabled = false;
        d.dyn808.kick_duck_db = 0.0;
      }
      return true;
    case Remedy::KickDuckOff:
      if (!d.dyn808.kick_duck_enabled) return false;
      d.dyn808.kick_duck_enabled = false;
      d.dyn808.kick_duck_db = 0.0;
      return true;
    case Remedy::GlueDown:
      if (!d.glue.enabled) return false;
      d.glue.max_gr_db *= 0.5;
      if (d.glue.max_gr_db < 0.3) d.glue.enabled = false;
      return true;
    case Remedy::HarmonicsDown:
      if (!d.harmonics.enabled) return false;
      d.harmonics.amount *= 0.5;
      if (d.harmonics.amount < 0.01) {
        d.harmonics.enabled = false;
        d.harmonics.amount = 0.0;
      }
      return true;
    case Remedy::MidSatDown:
      if (!d.midsat.enabled) return false;
      d.midsat.mix *= 0.4;
      if (d.midsat.mix < 0.03) {
        d.midsat.enabled = false;
        d.midsat.mix = 0.0;
      }
      return true;
    case Remedy::PresenceLiftDown:
      if (d.presence_lift_db <= 0.05) return false;
      d.presence_lift_db *= 0.5;
      if (d.presence_lift_db < 0.1) d.presence_lift_db = 0.0;
      d.tone_eq.bands[0].enabled = d.presence_lift_db > 0.0;
      d.tone_eq.bands[0].gain_db = d.presence_lift_db;
      return true;
    case Remedy::VocalControlDown: {
      bool changed = false;
      for (DynamicBandParams* b : {&d.presence_cut, &d.deess}) {
        if (!b->enabled) continue;
        b->max_gr_db *= 0.5;
        if (b->max_gr_db < 0.3) {
          b->enabled = false;
          b->max_gr_db = 0.0;
        }
        changed = true;
      }
      return changed;
    }
    case Remedy::RaiseGain:
    case Remedy::StopGain:
      return false;
  }
  return false;
}

}  // namespace stemy::genres::trap
