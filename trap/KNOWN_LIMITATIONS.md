# Known Limitations — Approved Trap Phase 3C C1

These are **accepted behaviors** of the approved chain, not defects claimed as fixed in this package.

---

## 1. Kick-punch / local crest loss

On kick-heavy, kick∩808 material, local crest (attack) loss can occur after mastering. Severity depends on the mix and the automatic operating point (gain / clip level / TP-hold engagement).

Cross-track C1 evaluation (2026-10-21) showed **uneven** outcomes:

| Track | Approx. mean local crest drop | Notes |
|---|---:|---|
| Reachin | ~2.9 dB (worst ~5.8) | Heavier TP-hold engagement |
| I Still Win | ~1.5 dB (occasional ~5 dB events) | In −9…−10 LUFS window |
| Like Magic | ~1.3 dB (worst ~3.4) | Quieter landing; milder crest stress |
| Experience (historical) | Vance stamps ~5–6 dB class | Origin of the punch complaint |

This is **mix- and operating-point-dependent**, not a uniform multi-dB collapse on every Trap title.

---

## 2. Primary stage previously identified

When local crest collapses at open/hot C1 operating points, prior stage-tap work attributes the bulk of crest loss to the **true-peak-aware TrapClipper hold** (`hold_true_peak` after SoftPeakRounder), not primarily to the final limiter or TruePeakSafety (limiter crest Δ often ~0–0.2 dB; TPS often inactive).

If punch is revisited, that clipper TP-hold path is the first investigation target — **no fix is included here**.

---

## 3. Listening follow-up (2026-10-24) — no chain change

Vance-requested spots after blind A/B:

- **I Still Win ~145.5 s:** softer kick + thinner 808 — clipper primary for crest; limiter contributed additional body/peak reduction. Thinning appeared in **both** unadjusted and loudness-matched conditions (real processing difference).  
- **Like Magic ~34.2 s:** softer kick with dominant sub — premaster already kick-light vs sub; further softening from **clipper**; limiter hypothesis not supported.

**Conclusion recorded:** **NO CHANGE** to the approved C1 chain for those complaints.

---

## 4. Automatic loudness targeting

C1 search uses a LUFS **window** and gates; it does **not** hard-lock every title to −9.0…−10.0 LUFS. Cross-track examples under C1 included outputs outside that band (e.g. Reachin ~−8.9, Like Magic ~−11.1) while still meeting ≤ −1.0 dBTP.

---

## 5. Experimental code in the tree

Experimental Trap features may exist in source with defaults OFF. They are **not** part of the approved C1 product behavior. Enabling them is out of scope for this handoff.

---

## 6. Provenance / reproducibility caveats

- Trap genre sources were **untracked** at git HEAD `ad4a1a5`; this package freezes the evaluation working-tree snapshot.  
- Binary byte-identity across machines/compilers is not guaranteed; compare behavior and hashes as documented in `BUILD_AND_TEST_REPORT.md`.  
- Hip-Hop remains on its own approved freeze; do not treat this Trap package as a Hip-Hop change.
