# HBME Phase 1 Implementation Plan

**Phase:** 1 — Offline measurement and frequency-analysis baseline  
**Status:** Planned  
**Definition of done:** Two validated file-based pipelines, reproducible reports,
C11 API tests and no unsupported cross-domain inference.

## 1. Phase 1 objective

Deliver a Linux desktop command-line prototype that can:

1. Load a fingerprint image and estimate patch-level ridge spatial frequency
   and orientation.
2. Load a calibrated, uniformly sampled vibration CSV and estimate per-axis
   Welch PSD and descriptive acceleration statistics.
3. Export versioned JSON and CSV reports with full units and acquisition or
   image-scale metadata.
4. Reproduce results from the same data and analysis options.

Phase 1 does not include sensor acquisition, GUI, haptics, EEG, medical claims,
biometric matching or multimodal machine-learning fusion.

## 2. Work packages

### WP1 — Repository and build foundation

**Tasks**

- Create the repository layout described in the technical specification.
- Configure CMake, C11, installable public headers and version metadata.
- Add compiler warnings, CTest and ASan/UBSan build presets.
- Pin KissFFT and record its BSD-3-Clause licence in `NOTICE`.
- Add a backend abstraction so DSP code does not include KissFFT headers.

**Exit criteria**

- Clean configure/build on the target Linux environment.
- Public header compiles as C11 and can be included from a small C program.
- No warnings under the selected strict warning set.
- Licence and dependency versions are recorded.

### WP2 — Core context, errors and memory contracts

**Tasks**

- Implement context config init/create/destroy.
- Implement status-string and version functions.
- Add overflow-safe image and signal size calculations.
- Enforce maximum image-pixel and sample-frame limits.
- Implement result destructors and failure-path cleanup.
- Define context concurrency contract and test separate independent contexts.

**Exit criteria**

- Null, malformed and over-limit arguments fail with deterministic status codes.
- Destroy functions tolerate zero-initialised results and null contexts.
- ASan/UBSan show no leaks, invalid access or undefined behavior in tests.

### WP3 — FFT backend and numerical primitives

**Tasks**

- Implement 1D real/complex transform wrappers around KissFFT.
- Implement separable 2D transform by rows and columns.
- Add Hann, Hamming and rectangular windows.
- Add DC removal and finite-value checks.
- Validate transform scaling and bin-index conventions with independent
  reference calculations.

**Exit criteria**

- Known sine-wave bins and synthetic 2D gratings appear in the expected bins.
- Forward/inverse or energy-normalization tests meet documented tolerance.
- Backend details do not appear in public headers.

### WP4 — Fingerprint spatial-analysis MVP

**Tasks**

- Implement PGM and PNG image loading with strict bounds checks.
- Require explicit PPI metadata for cycles/mm output.
- Convert images to canonical 8-bit grayscale.
- Implement local contrast checks and overlapping patch extraction.
- Apply mean removal and 2D Hann window.
- Implement 2D spectral peak selection and ridge orientation convention.
- Compute patch features and robust image-level summary statistics.
- Export patch-level and aggregate JSON/CSV results.

**Exit criteria**

- Synthetic gratings meet frequency and orientation accuracy gates in the
  technical specification.
- Unknown PPI produces cycles/pixel only.
- Blank and low-contrast patches are rejected and coverage is reported.
- Every output includes algorithm parameters and scale metadata.

### WP5 — Vibration-analysis MVP

**Tasks**

- Implement a strict CSV reader for timestamp and one-to-three acceleration
  channels.
- Validate timestamp monotonicity and uniform sampling tolerance.
- Convert supported source units to SI in the import layer and record the
  conversion; the core API receives m/s^2 only.
- Implement detrending, windowing and Welch PSD.
- Compute RMS, peak absolute acceleration, crest factor and dominant PSD peak.
- Export PSD and channel statistics to JSON/CSV.

**Exit criteria**

- Synthetic sine and mixed-frequency fixtures meet frequency and RMS gates.
- Frequency resolution and Nyquist values match formulas.
- Invalid units, timestamps, channel counts and non-finite samples fail safely.
- Reports state sensor/acquisition metadata and all analysis options.

### WP6 — CLI, reproducible reports and user workflow

**Tasks**

- Implement `hbme info`, `hbme fingerprint analyze` and
  `hbme vibration analyze` commands.
- Provide clear error messages and non-zero exit codes.
- Embed HBME version, backend version, input checksum, measurement units,
  scale/calibration and analysis options in every report.
- Add example synthetic datasets and end-to-end scripts.

**Exit criteria**

- A new researcher can run both analyses from documented commands.
- Reports can be regenerated from the same input and options.
- No silent unit assumptions or hidden resampling occurs.

### WP7 — Verification, documentation and Phase 1 freeze

**Tasks**

- Run unit, integration, regression and negative-input tests.
- Run debug, optimized, ASan and UBSan builds.
- Compare selected numerical outputs with Python/NumPy/SciPy reference scripts.
- Review units, labels, scientific claims, privacy behavior and dependency notices.
- Freeze the v0.1 report schema and public header after API review.

**Exit criteria**

- All Phase 1 release gates in the technical specification pass.
- Known limitations are documented.
- No raw human measurement data is required for the automated test suite.

## 3. Test data strategy

Start with generated data only:

**Fingerprint fixtures**

- Horizontal, vertical and rotated ridge-like sinusoidal textures.
- Multiple known spatial frequencies.
- Known PPI values and unknown-PPI variants.
- Additive noise, contrast changes, blank regions and cropped boundaries.

**Vibration fixtures**

- Single tones at exact FFT bins and between-bin frequencies.
- Two- and three-tone mixtures.
- DC offset, linear drift and white-noise cases.
- Three-axis signals with different amplitudes and phases.
- Invalid timestamps, missing rows, NaN/Inf and wrong unit metadata.

Only after synthetic acceptance gates pass should a separate, consented and
appropriately licensed human dataset be considered. Do not use personal
fingerprint records as ordinary development fixtures.

## 4. Phase 1 acceptance matrix

| Area | Test | Acceptance |
|---|---|---|
| Image FFT | Synthetic spatial-frequency peak | Within one FFT bin |
| Ridge orientation | Rotated clean grating | Within 3 degrees |
| Scale conversion | Cycles/pixel to cycles/mm | Exact formula within floating-point tolerance |
| Missing scale | PPI absent | No cycles/mm value emitted |
| Image quality | Blank/low-contrast patches | Rejected and coverage reduced |
| Vibration PSD | Known clean sine | Peak within one PSD bin |
| Vibration amplitude | Coherent sine fixture | RMS error <= 3% |
| Frequency axis | Sample rate and segment length | Correct df and Nyquist |
| Input validation | NaN, Inf, overflow, malformed CSV | Safe, explicit failure |
| Reproducibility | Same input/options twice | Identical metadata and numerically stable output |
| Memory safety | ASan/UBSan suite | No reported errors |
| Scientific scope | Reports and CLI text | No inference of brainwave/health/identity or fused biological frequency |

## 5. Deferred phases

- **Phase 2:** Real sensor acquisition adapters, calibration workflow and
  acquisition metadata UI; optional fingerprint-quality comparator.
- **Phase 3:** Desktop graphical workstation, repeat-session analysis and
  controlled cross-domain statistical study tooling.
- **Phase 4:** Optional tactile actuator output for controlled experiments,
  with independent safety controls and no assumed therapeutic effect.

Each phase requires its own scientific, safety and data-quality gate. Passing
Phase 1 does not validate a biological relationship between fingerprints and
body vibration.

## 6. Recommended first implementation sequence

1. WP1 and WP2: build system, C API contracts, validation and memory ownership.
2. WP3: FFT backend and test fixtures.
3. WP4: fingerprint image pipeline.
4. WP5: vibration PSD pipeline.
5. WP6: CLI and reproducible output.
6. WP7: independent numerical verification and release review.

This sequence minimises rework: the FFT and validation foundation is shared,
while the two scientific pipelines remain independently testable.
