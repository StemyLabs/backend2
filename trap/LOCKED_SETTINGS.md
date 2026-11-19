# Locked Settings — Trap Phase 3C C1 (`trap-p3c-C1`)

Values are taken from `config/trap/C1_floor-0.5.json` and `TrapParameters` / chain source defaults.  
**Legend:** `CONFIG` = set in approved JSON · `DEFAULT` = source default used because JSON omits it · `AUTO` = selected per input by the optimizer · `CODE` = hard-coded in processing path

---

## 1. Approved configuration file overrides (`CONFIG`)

From `config/trap/C1_floor-0.5.json` (SHA-256 `b3e18125…`):

| Key | Value | Kind |
|---|---|---|
| `genre_id` | `trap` | CONFIG |
| `version` | `trap-p3c-C1` | CONFIG |
| `stages.clip_true_peak_aware` | `true` | CONFIG |
| `parameters.limiter_release_open_ms` | `150.0` | CONFIG |
| `parameters.gate_crest400_p10_floor_db` | `5.0` | CONFIG (overrides default 5.5) |
| `parameters.gate_crest400_p10_max_drop_db` | `4.0` | CONFIG (overrides default 3.5) |

All other parameters use **source defaults** below unless the adaptive engine derives per-track decisions.

---

## 2. Stage order (`CODE` — `TrapChain::process`)

1. Input gain  
2. Low-end / adaptive HPF (`LowEndControl`)  
3. Dyn808 (+ kick duck)  
4. Sub-sustain duck (**disabled** under C1 defaults)  
5. Harmonics  
6. Glue  
7. Transient restore  
8. Tone EQ / presence / de-ess / mid sat  
9. TrapClipper (SoftPeakRounder + TP-aware hold when enabled)  
10. ISP Limiter  
11. TruePeakSafety + output safety  

---

## 3. True peak / limiter (`DEFAULT` + C1)

| Setting | Value | Kind |
|---|---|---|
| `tp_ceiling_dbtp` | −1.0 | DEFAULT |
| TruePeakSafety | enabled; ceiling = `tp_ceiling_dbtp`; OS factor 4 | CODE |
| `limiter_lookahead_ms` | 1.5 | DEFAULT |
| `limiter_true_peak_oversample` | 4 | DEFAULT |
| `limiter_ceiling_offset_db` | 0.30 | DEFAULT |
| `limiter_release_ms` | 80 (non-open fallback) | DEFAULT |
| `limiter_release_open_ms` | **150** | CONFIG (C1) |
| Limiter true-peak aware | yes (shared ISP limiter) | CODE path |

---

## 4. Clipper (`DEFAULT` + C1 enable)

| Setting | Value | Kind |
|---|---|---|
| `clip_true_peak_aware` | **true** | CONFIG |
| `clip_tp_window_ms` | 0.35 | DEFAULT |
| `clip_drive` | 2.0 | DEFAULT |
| `clip_oversample` | 4 | DEFAULT |
| `clip_offsets_db[6]` | {4.0, 3.0, 2.0, 1.5, 1.0, 0.5} | DEFAULT |
| `clip_max_level_open` | 6 | DEFAULT |
| `clip_start_level_open` | 3 | DEFAULT |
| `clip_tp_lf_hold` | false | DEFAULT (experimental OFF) |
| `clip_tp_kick_freeze` | false | DEFAULT (experimental OFF) |
| `clip_tp_asym_hold` | false | DEFAULT (experimental OFF) |

Clip **level** and resulting ceiling are **AUTO** (search). Ceiling ≈ TP ceiling + offset for selected level (e.g. open level 4 → ~+0.5 dBFS with −1.0 TP).

---

## 5. Loudness search / optimizer (`DEFAULT`)

| Setting | Value | Kind |
|---|---|---|
| Search window LUFS | −11.0 … −6.5 | DEFAULT (`search_floor_lufs` / `search_ceiling_lufs`) — **not** a hard −9.26 target |
| `search_step_db` | 0.5 | DEFAULT |
| `search_local_transient_aware` | false | DEFAULT (experimental OFF) |
| `gate_limiter_avg_gr_db` | 1.5 | DEFAULT |
| `gate_limiter_max_gr_db` | 6.0 | DEFAULT |
| `gate_limiter_p95_gr_db` | 3.0 | DEFAULT |
| `gate_kick_rise_max_loss_db` | 1.0 | DEFAULT |
| `gate_snap_rise_max_loss_db` | 0.7 | DEFAULT |
| `gate_low_pumping_max_db` | 2.0 | DEFAULT |
| Crest400 floors | **5.0 / max drop 4.0** | CONFIG (C1) |

Limiter-stress soft-gate remedy order includes **ClipperDeeper** before StopGain (production search). Numeric thresholds unchanged by C1 JSON except crest400 floors and open release / TP-aware clip.

---

## 6. Low-end / 808 / transient / tone (defaults used under C1)

| Area | Notable defaults | Kind |
|---|---|---|
| Dyn808 | ratio 2.0; attack 30 ms; kick_duck_db 1.0; max GR by sustain class | DEFAULT + AUTO enable/depth |
| Harmonics | max amount 0.25; body target share 0.06 | DEFAULT + AUTO |
| Glue | min LRA 7 LU; max GR 2 dB; open-oriented | DEFAULT + AUTO |
| Transient restore | kick max 2 dB; snare max 1 dB | DEFAULT + AUTO (calibration) |
| Adaptive sub extension | **OFF** | DEFAULT (`enable_adaptive_sub_extension=false`) |
| Sub-sustain duck | **OFF** | DEFAULT |

---

## 7. Experimental features — inactive under approved C1

| Feature | Default | In C1 JSON? |
|---|---|---|
| `clip_tp_lf_hold` | false | No |
| `clip_tp_kick_freeze` | false | No |
| `clip_tp_asym_hold` | false | No |
| `enable_sub_sustain_duck` | false | No |
| `search_local_transient_aware` | false | No |
| `enable_adaptive_sub_extension` | false | No |

---

## 8. Per-track AUTO examples (evaluation results — **not** locked universals)

Recorded under C1 automatic search (examples only):

| Track | Input LUFS | Gain (dB) | Clip level | Output LUFS | TP (dBTP) |
|---|---:|---:|---:|---:|---:|
| Bumpman Experience | ≈ −19.8 | 11.75 | 4 | −9.263 | −1.027 |
| Reachin | −20.76 | 13.26 | 4 | −8.873 | −1.031 |
| I Still Win | −23.01 | 15.01 | 3 | −9.704 | −1.048 |
| Like Magic | −29.18 | 18.68 | 6 | −11.146 | −1.050 |

Do **not** hard-code these gains/clip levels into a product “preset” as if they were fixed for all songs.
