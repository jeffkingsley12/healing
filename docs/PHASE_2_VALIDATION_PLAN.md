# HBME Phase 2 Validation Plan

**Status:** Foundation implemented; ready for consented real-world data collection  
**Baseline:** HBME `v0.1.0` public API (`include/hbme/hbme.h`) is frozen.

## 1. Completed Pre-Collection Architecture & Security Gates

- **P0 — Image dependency security verified**: `CMakeLists.txt` enforces
  `libpng >= 1.6.59` or a verified patched distribution build. On Debian 13,
  `libpng16 (1.6.48-1+deb13u6)` explicitly backports the fix for
  `CVE-2026-46675` (recorded in `NOTICE` and reported by `hbme info`).
- **P1 — Measurement metadata (`hbme_metadata.h` / `hbme_metadata.c`)**:
  pseudonymous subject IDs (rejects `@`/email), ISO-8601 UTC timestamps, device
  and calibration references, mounting method (ISO 5348:2021), Nyquist
  anti-alias validation, and SHA-256 input provenance.
- **P1 — Independent quality & calibration (`hbme_quality.h` / `hbme_quality.c`)**:
  spatial-domain fingerprint quality (foreground fraction, `p10–p90` contrast,
  clipping, structure-tensor coherence, orientation continuity, and curvature
  dispersion flags), time-domain vibration quality (clipping, dropout, MAD
  outliers, stationarity CV, second-difference SNR), and static 3-axis gravity
  calibration check (`hbme vibration calibrate-check`).
- **P1/P2 — Repeatability & exploratory comparison (`hbme_experiment.h` / `hbme_experiment.c`)**:
  within-modality repeatability (mean, SD, CV%, median, IQR, axial circular
  statistics) and exploratory cross-modal association (Pearson `r`, tie-aware
  Spearman `rho`) with separate units, underpowered warnings (`n < 20`),
  `exploratory_only: true`, and `causation_implied: false`.
- **Curved-ridge synthetic validation**: analytical concentric whorl and
  Gaussian arch fixtures verify patch-level frequency and orientation tracking
  beyond straight gratings.

## 2. Five Required Gates Before Real-World Scientific Claims

| Gate | Requirement |
|---|---|
| Real fingerprints | Consented, documented images across curvature, dryness/pressure, and sensor types |
| Spatial ground truth | Independent orientation & ridge-spacing annotations |
| Accelerometers | Traceable calibration, axis alignment, and ISO 5348:2021 mounting notes |
| Sampling integrity | Documented hardware anti-aliasing, clock drift, jitter, and sensor bandwidth |
| Repeatability | Repeated same-subject measurements quantifying intra-session & inter-session variance |

## 3. Priority Roadmap

- **P0**: Real fingerprint dataset testing; calibrated accelerometer hardware workflow.
- **P1**: Consistent manifest capture and quality gating on every session.
- **P2**: Pre-registered, adequately powered cross-modal statistical studies.
- **P3**: Desktop GUI workstation layered on the stable C11 API.
