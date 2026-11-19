# Ali Integration Notes — Trap Phase 3C C1

Derived from the packaged source. Distinguishes **existing** functionality from future work.

---

## 1. Primary entry points (existing)

| Surface | Location | Role |
|---|---|---|
| CLI | `tools/stemy_trap_master/main.cpp` → `stemy_trap_master` | Batch: WAV in → WAV out + optional JSON report / stage taps |
| Engine API | `TrapMasteringEngine::process_file(...)` | `include/stemy/genres/trap/trap_mastering_engine.h` |
| Chain API | `TrapChain::prepare` / `process` | Lower-level stereo buffer processing with a `TrapDecision` |
| Config | `stemy::config::load_trap_config(path, TrapParameters&)` | JSON → parameters |

Hip-Hop `stemy_master` is also built in this tree for shared-library completeness; the **approved Trap product path** is `stemy_trap_master` + C1 JSON.

---

## 2. Build / consume

```text
handoff/STEMY_TRAP_DSP_FINAL/
  CMakeLists.txt
  include/stemy/...
  src/...
  tools/stemy_trap_master/
  config/trap/C1_floor-0.5.json
  third_party/{pffft,dr_wav,nlohmann,googletest}
```

Link against `stemy_dsp` (static) + `stemy_pffft`. Public includes under `include/`.

CMake ≥ 3.20, C++20. GoogleTest is vendored (offline tests).

---

## 3. Audio I/O assumptions (verified)

| Item | Behavior |
|---|---|
| Channels | **Stereo required** (`TrapChain` errors otherwise) |
| Sample rate | Native rate preserved; allowed rates enforced by `wav_io` (e.g. 44.1k / 48k used in eval) |
| Processing | Float buffers internally |
| Output WAV | Float WAV from `process_file` / tool (export-to-24-bit is a separate tool if needed) |
| Resampling | **Not** performed by the Trap engine; caller supplies desired rate |

---

## 4. Processing model

- **Offline / file-oriented:** `TrapMasteringEngine` analyzes the input, classifies state, runs a gain/clip search with soft/hard gates, then renders the final decision through `TrapChain`.
- **Not claimed:** real-time/safe plugin callback API, lock-free audio thread design, or DAW hosting. Those would be future integration work.
- State lifetime: prepare chain per render with the final `TrapDecision`; do not assume a long-lived realtime graph without additional design.

---

## 5. Configuration

```bash
stemy_trap_master in.wav out.wav --config config/trap/C1_floor-0.5.json --report-json report.json
```

- Missing/invalid JSON → tool exits non-zero with loader error message.
- C1 sets version `trap-p3c-C1`, enables TP-aware clipper, open release 150 ms, crest400 floors 5.0/4.0.
- Unspecified keys keep `TrapParameters` defaults (including experimental flags **OFF**).

---

## 6. Reproducing a C1 run

1. Build this package (Release).  
2. Run `stemy_trap_master` with `config/trap/C1_floor-0.5.json`.  
3. Compare report fields: `config_version`, `final_decision.input_gain_db`, `clip_level`, `output_metrics.lufs_i`, `true_peak_dbtp`, `stop_reason`.  
4. Expect **automatic** gain/clip selection per input — not fixed Experience numbers.

---

## 7. Integration questions Ali should resolve

- Host format (service vs library embed) and whether float out or PCM24 export is required.  
- Where the approved JSON lives in deployment.  
- Whether Hip-Hop and Trap share one binary or separate products (sources co-exist in `stemy_dsp` today).  
- Any need for a realtime/plugin wrapper (not provided here).

---

## 8. What this package does **not** invent

- No new plugin API  
- No guarantee of sample-identical binaries across OS/compilers without matching the evaluation toolchain  
- No kick-punch remediation layer
