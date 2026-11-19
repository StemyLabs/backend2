# Build and Test Report — STEMY Trap Final Handoff v1 (2026-10-24)

This report records commands **actually executed** during packaging validation in an isolated staging tree at `handoff/STEMY_TRAP_DSP_FINAL/`. The user’s working tree was not cleaned or reset.

## Environment

| Item | Value |
|---|---|
| Host | Linux `6.8.0-138-generic` x86_64 (Ubuntu 22.04) |
| CMake | 4.3.4 (`STEMY_DSP_ENGINE/.conda-env/bin/cmake`) |
| C/C++ compiler | GNU 11.4.0 (`/usr/bin/cc`, `/usr/bin/c++`) |
| Build type | `Release` |
| Python (CMake find) | 3.14.7 from `.conda-env` |
| Staging root | `handoff/STEMY_TRAP_DSP_FINAL` |
| Git HEAD (repo at packaging) | `ad4a1a5ccd3c42b0ac08e94585a33792532c9afc` |
| Branch | `trap-phase2` |
| Hip-Hop tag `hiphop-final-approved` | unchanged at `53541fa6026682d4aa9236b8ac7cdec62b1977ec` |

## Provenance checks

| Artifact | SHA-256 |
|---|---|
| Approved config `config/trap/C1_floor-0.5.json` | `b3e1812531d2506f0a85e420d3b3cbd00ece71c6369c51e0e42628a3d26783a8` |
| Same file in `cross_track_punch_eval_2026-10-21/configs/` | identical |
| Evaluation binary (`stemy_trap_master`, REPORT.md) | `8bfa860a4e267859325dd17095af40c7d292421077f2915719c2bdc31d1103e3` |
| Staged Release rebuild `build/tools/stemy_trap_master/stemy_trap_master` | `8bfa860a4e267859325dd17095af40c7d292421077f2915719c2bdc31d1103e3` |
| Repo `build/tools/stemy_trap_master/stemy_trap_master` | `8bfa860a4e267859325dd17095af40c7d292421077f2915719c2bdc31d1103e3` |

**Result:** staged binary is **byte-identical** to the approved evaluation binary on this toolchain.

Trap genre sources were **untracked** at Git HEAD `ad4a1a5`. Provenance is therefore the staged Trap + shared sources that rebuild to the evaluation binary hash, not the commit alone.

## Configure

```bash
export PATH="$REPO/.conda-env/bin:$PATH"
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
```

**Result:** success (configure ~1.3s). Log: `BUILD_CONFIGURE.log` (staging only; not shipped in ZIP).

## Build

```bash
cmake --build build -j
```

**Result:** success. Targets built include `stemy_dsp`, `stemy_trap_master`, `stemy_tests`, and other tools present in the tree. Log: `BUILD_COMPILE.log` (staging only; not shipped in ZIP).

## Experimental options under C1

Verified inactive for approved path:

- `C1_floor-0.5.json` contains no experimental keys (`kick_freeze`, asymmetric/LF hold, sub-sustain duck, local-transient search, adaptive low-end).
- Source defaults in `trap_parameters.h`: `clip_tp_kick_freeze=false`, `clip_tp_lf_hold=false`, `enable_sub_sustain_duck=false`, `search_local_transient_aware=false`, `enable_adaptive_sub_extension=false`.

## Tests

### Full suite (first run, before packaging hiphop/dev configs)

```bash
ctest --test-dir build --output-on-failure
```

**Result:** 175 / 180 passed, 5 failed (log: `TEST_FULL.log`).

Failures were **missing config files** in the staging tree, not Trap C1 DSP regressions:

| Test | Cause |
|---|---|
| `FinalApprovedConfig.LoadsR1EquivalentCleanLoudness` | missing `config/hiphop/final_approved.json` |
| `FinalR2Config.ExpandsCleanLoudnessBudgetOnly` | same |
| `FinalV2Config.PromotesR2cBWithoutChangingApproved` | missing `config/hiphop/final_v2.json` |
| `TrapConfig.LoadsDevelopmentConfig` | missing `config/trap/dev_phase2.json` |
| `HipHopV2Freeze.FinalV2RenderMatchesTagBuild` | missing `config/hiphop/final_v2.json` |

After copying the required Hip-Hop production/freeze JSON files and `config/trap/dev_phase2.json` into the stage (no Trap C1 or DSP edits), the focused suite below was re-run.

### Focused suite (authoritative validation for this handoff)

```bash
ctest --test-dir build --output-on-failure \
  -R 'Trap|HipHopV2Freeze|HipHopChain|FinalApproved|FinalR2|FinalV2|TrapConfig'
```

**Result:** **100% passed — 103 / 103** (4 TrapReference cases skipped: require external reference WAVs not packaged). Wall time ~150 s. Log: `TEST_FOCUSED_RERUN.log`.

Includes:

- All Trap unit / DSP / engine / rate tests
- `HipHopV2Freeze.FinalV2RenderMatchesTagBuild` — **Passed**
- Hip-Hop config load / FinalApproved / FinalR2 / FinalV2 tests — **Passed**
- `TrapConfig.LoadsDevelopmentConfig` — **Passed**

## Binary reproducibility

On this host/toolchain (GCC 11.4.0, CMake 4.3.4, Release), the staged `stemy_trap_master` SHA-256 matches the evaluation artifact exactly. Other platforms/compilers may differ; integrators should treat sonic/config identity as primary and re-verify binary hash only when using the same toolchain.

## Packaging note

Build outputs (`build/`), ctest logs, and local absolute paths are **excluded** from `STEMY_Trap_Final_Handoff_v1_Oct24-2026.zip`. Source, approved configs, docs, and `SOURCE_MANIFEST.json` are included.

## Hip-Hop freeze / tags

Tag `hiphop-final-approved` remained `53541fa6…` throughout packaging. No Hip-Hop release, tag, or commit was created or moved by this task.
