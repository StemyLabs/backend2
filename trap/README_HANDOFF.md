# STEMY Trap DSP — Final Handoff (Phase 3C C1)

**Approved product:** Trap offline mastering chain — Phase 3C **C1**  
**Config version string:** `trap-p3c-C1`  
**Approved config file:** `config/trap/C1_floor-0.5.json`  
**Package ID:** `STEMY_Trap_Final_Handoff_v1_Oct24-2026`  
**Package date:** 2026-10-24

This package is the Vance-approved Trap chain for Ali integration. It is **not** a kick-punch fix and does **not** supersede the frozen Hip-Hop release.

---

## What is approved

| Item | Identity |
|---|---|
| Evaluation config | `C1_floor-0.5.json` (SHA-256 `b3e1812531d2506f0a85e420d3b3cbd00ece71c6369c51e0e42628a3d26783a8`) |
| Config version | `trap-p3c-C1` |
| Evaluation binary SHA-256 | `8bfa860a4e267859325dd17095af40c7d292421077f2915719c2bdc31d1103e3` |
| Git HEAD at evaluation packaging notes | `ad4a1a5` (Hip-Hop handoff commit on branch `trap-phase2`) |
| Trap genre sources at that HEAD | **Untracked** in git — provenance is the working-tree Trap sources that rebuild to the evaluation binary hash |

### Provenance note (critical)

Git commit `ad4a1a5` alone does **not** contain the Trap genre tree. The approved implementation is the Trap source snapshot that, together with the shared engine, produces the evaluation binary hash above. This package captures that working-tree Trap + shared dependency set used for the C1 cross-track evaluation (`cross_track_punch_eval_2026-10-21`).

A Release rebuild of this package should be compared to binary SHA `8bfa860a…`. Exact byte identity is toolchain-dependent; see `BUILD_AND_TEST_REPORT.md`.

---

## Included

- Trap genre sources (`src/genres/trap`, `include/stemy/genres/trap`)
- Shared DSP / analysis / audio / config / mastering needed to build
- Hip-Hop genre sources **for library linkage only** (frozen Hip-Hop product remains separate)
- CLI: `stemy_trap_master` (primary), plus analyze/export/master/stage-audit tools present in the tree
- Approved C1 JSON config
- Unit/regression tests (Trap + shared + Hip-Hop freeze coverage as packaged)
- Vendored third_party: pffft, dr_wav, nlohmann/json, GoogleTest
- Docs: this README, `LOCKED_SETTINGS.md`, `ALI_INTEGRATION.md`, `KNOWN_LIMITATIONS.md`, `BUILD_AND_TEST_REPORT.md`, `SOURCE_MANIFEST.json`

## Excluded

- Client premaster / commercial WAVs
- Full-length diagnostic or master renders
- Blind listening A/B WAVs and answer keys
- Experimental candidate configs/audio (E1–E15, R8A, adaptive low-end scratch configs, etc.)
- Unrelated Hip-Hop experimental R2+ work and evaluation_outputs corpora

---

## How to build and test

Requires: CMake ≥ 3.20, C++20 compiler (GCC 11+ verified), Linux.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
# Or focused:
ctest --test-dir build -R 'Trap|HipHopV2Freeze|HipHopChain' --output-on-failure
```

See `BUILD_AND_TEST_REPORT.md` for commands actually run in this packaging session and pass/fail totals.

## How to run approved C1

```bash
./build/tools/stemy_trap_master/stemy_trap_master input.wav output.wav \
  --config config/trap/C1_floor-0.5.json \
  --report-json report.json
```

Native sample rate is preserved (no forced resample). Stereo float processing; WAV I/O via dr_wav.

## Experimental code present but inactive under C1

The source snapshot may contain experimental paths (kick-freeze TP-hold, asymmetric hold, LF-only hold, sub-sustain duck, local-transient-aware search, adaptive sub extension). Under `C1_floor-0.5.json` these remain at **source defaults = OFF** and are **not** set in the JSON. Do not enable them for the approved product path.

## Distinction from experiments

| Artifact | Status |
|---|---|
| Phase 3C C1 (`trap-p3c-C1`) | **Approved** — this package |
| E3 / E12 / E13 / R8A / E15 etc. | Rejected or experimental — **not** shipped as product |
| Kick-punch “fix” candidates | None approved; known limitation documented |

## Prerequisites for Ali

- Integrate offline (batch) mastering entry via `TrapMasteringEngine` / `stemy_trap_master`
- Supply stereo WAV inputs; respect engine sample-rate handling
- Ship/load `C1_floor-0.5.json` (or equivalent locked parameter set)
- Keep Hip-Hop approved release on its own frozen package/tag

Further interface detail: `ALI_INTEGRATION.md`. Locked values: `LOCKED_SETTINGS.md`. Accepted limitations: `KNOWN_LIMITATIONS.md`.
