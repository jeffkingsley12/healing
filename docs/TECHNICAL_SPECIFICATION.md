# HBME C11 Technical Specification

**Document:** HBME-TS-001  
**Version:** 0.1 (architecture proposal)  
**Status:** Proposed / not yet implemented  
**Target:** Linux desktop first; portable C11 library  

## 1. Purpose and scope

The Human Biofrequency Mapping Engine (HBME) is a local desktop research tool
for extracting measurable frequency-domain features from two types of input:

- Fingerprint images, treated as two-dimensional spatial signals.
- Mechanical vibration time series, captured by calibrated contact sensors or
  accelerometers and treated as time-domain signals.

The system is a measurement and signal-analysis platform. It is not a medical
device, diagnostic system, biometric identification product, brainwave reader,
or validated biofeedback treatment system.

### 1.1 Research questions HBME can investigate

1. What spatial-frequency peaks and ridge-orientation distributions can be
   measured in a fingerprint image with known pixel scale?
2. What temporal-frequency components and acceleration levels are present in
   a calibrated mechanical-vibration recording?
3. How repeatable are those measurements when acquisition conditions are
   controlled?
4. Can a future, appropriately designed study test statistical associations
   between independently measured fingerprint features and mechanical-vibration
   features?

Question 4 is exploratory. No relationship is presumed, and the initial
software must not create a combined "human frequency" score.

### 1.2 Out of scope for v0.1 / Phase 1

- Inferring EEG, brainwave state, emotional state, health status or organ health
  from a fingerprint.
- Treating a fingerprint's spatial frequency (cycles/mm) as a temporal
  frequency (Hz).
- Fingerprint identity matching, identity search, or biometric enrollment.
- Clinical diagnosis, treatment recommendation or claims of therapeutic
  efficacy.
- Direct hardware acquisition, Bluetooth/USB sensor discovery, actuator
  control, haptic output or binaural-beat generation.
- Multimodal machine-learning fusion. Feature-level association research may
  be considered only after independent pipelines and data quality are validated.

## 2. Scientific measurement model

### 2.1 Fingerprint images: spatial frequency

A fingerprint image is a sampled 2D intensity field, I(x,y). Ridges and valleys
form spatial patterns. A 2D Fourier transform, applied to a suitably windowed
image patch, expresses the image in spatial-frequency coordinates.

The engine reports:

- Dominant ridge spatial frequency in cycles/pixel.
- Dominant ridge spatial frequency in cycles/mm when image scale is known.
- Ridge tangent orientation in degrees, modulo 180 degrees.
- Per-patch spectral peak contrast and an algorithmic confidence indicator.
- Valid-patch coverage and robust aggregate statistics.

Physical conversion requires scanner scale metadata. For a scanner with
resolution PPI (pixels per inch):

`cycles_per_mm = cycles_per_pixel * PPI / 25.4`

If PPI is absent or unreliable, the result remains in cycles/pixel. HBME must
not guess the scale from an image's apparent dimensions.

The dominant Fourier peak indicates the normal direction of the ridge pattern;
the ridge tangent orientation is perpendicular to that wave-vector direction.
The implementation must document its angle convention and test it with
rotated synthetic gratings.

### 2.2 Mechanical vibration: temporal frequency

A vibration recording is a sampled acceleration time series. Phase 1 accepts
uniformly sampled, already calibrated acceleration values in m/s^2. The
sampling frequency is `fs` samples/second and the Nyquist frequency is `fs/2`.

The engine reports:

- Per-channel power spectral density (PSD), in (m/s^2)^2/Hz.
- Frequency-bin locations in Hz.
- RMS and peak absolute acceleration in m/s^2.
- Crest factor and dominant in-band PSD peak.
- Segment count and frequency resolution.

The recommended estimator is Welch's averaged modified periodogram: segment
with overlap, remove DC or linear trend as configured, apply a documented
window function, calculate the one-sided periodogram, and average across
segments. PSD normalization must account for sample rate, window energy, and
one-sided-spectrum scaling.

Software cannot remove aliasing that has already occurred during acquisition.
The acquisition hardware must apply an analogue anti-alias low-pass filter
appropriate to the selected sample rate. Sample rate, analogue filter and sensor
bandwidth must be recorded with each dataset.

### 2.3 Do not conflate the domains

Spatial frequency (cycles/mm) and temporal frequency (Hz) are dimensionally
different measurements. A conversion would require a physically justified
model and additional measured quantities; there is no general conversion from
fingerprint ridge spacing to a person's vibration rate.

The two analysis pipelines may share FFT code and reporting infrastructure,
but their outputs must remain separately typed, separately unit-labelled and
separately validated. No cross-domain composite score is permitted in Phase 1.

## 3. System architecture

### 3.1 Components

1. **Public C11 API** — stable structs, status codes, context and analysis entry
   points. No GUI or file-format dependency leaks into the public API.
2. **Core** — validation, context lifecycle, memory ownership, error reporting,
   limits and versioning.
3. **FFT backend** — initially KissFFT, isolated behind an internal adapter.
4. **Fingerprint pipeline** — image validation, grayscale preparation,
   contrast handling, patch extraction, 2D transform, spectral peak analysis,
   aggregation.
5. **Vibration pipeline** — CSV import, calibration/units validation,
   detrending, windowing, Welch PSD, peak extraction and signal statistics.
6. **I/O layer** — PNG/PGM image input, CSV measurement input, JSON/CSV output.
7. **CLI** — file-based reproducible analysis commands.
8. **Validation suite** — synthetic signals/images with known ground truth,
   regression tests, numerical cross-checks and sanitizer runs.
9. **Optional research tooling** — Python scripts for plots and independent
   numerical comparison. Python is not on the C engine's runtime path.

### 3.2 Data flow

```text
Fingerprint PNG/PGM                     Calibrated sensor CSV
        |                                         |
        v                                         v
Image decoder / metadata                  CSV parser / metadata
        |                                         |
        v                                         v
Image validation                         Signal validation
        |                                         |
        v                                         v
Patch extraction                          Calibration check
        |                                         |
        v                                         v
2D window + FFT                            Detrend + window
        |                                         |
        v                                         v
Ridge peak / orientation                  Welch PSD / statistics
        |                                         |
        +------------------+----------------------+
                           |
                           v
                  Unit-labelled results
                           |
                           v
                    JSON / CSV / plots
```

The pipelines meet at the reporting layer only. The reporting layer may place
separate results in one experiment report, but it must not merge their units or
imply causation.

### 3.3 Concurrency and determinism

Phase 1 should be single-threaded and deterministic for identical inputs,
compiler settings and backend version. Different contexts may be used
independently. A single context is not promised to be safe for concurrent calls
until this is explicitly tested and documented. Avoid hidden global mutable
state. Randomness is not required for the baseline algorithms.

### 3.4 Memory management

- Caller owns input image and signal buffers.
- HBME owns arrays allocated inside result structures.
- Every result has a matching destroy function that frees owned arrays and
  zeroes the structure.
- Context-owned FFT plans and scratch buffers are released by context destroy.
- Validate dimensions and multiplication overflow before allocation.
- Enforce configurable maximum image pixels and signal frames.
- Do not allocate per sample in the vibration processing loop.

## 4. Fingerprint spatial-analysis pipeline

### 4.1 Input contract

Phase 1 supports:

- 8-bit grayscale PNG.
- 8-bit binary PGM (P5); P2 may be added if needed for fixtures.
- Width, height, row stride and optional `ppi_x` / `ppi_y` metadata.
- A caller-provided ROI may be added after the baseline implementation.

The public API consumes a grayscale buffer. File decoding remains in the I/O
layer. Image metadata must not be inferred from unrelated file dimensions.

### 4.2 Processing stages

1. Validate pointer, dimensions, row stride, image-size multiplication and
   configured resource limits.
2. Validate physical scale. Zero PPI means unknown scale.
3. Convert decoder output to one canonical grayscale convention.
4. Estimate local contrast / foreground mask; reject blank or low-information
   patches using documented thresholds.
5. Divide the foreground into overlapping square patches.
6. Remove patch mean and apply a 2D Hann window (configurable later).
7. Execute a separable 2D FFT using the backend adapter.
8. Locate dominant non-DC spatial spectral peaks in the valid search region.
9. Convert peak coordinates to cycles/pixel and, only when scale is known,
   cycles/mm.
10. Derive ridge tangent orientation as perpendicular to the spectral
    wave-vector direction.
11. Calculate peak contrast relative to local/background spectral energy and
    an algorithmic confidence value.
12. Aggregate valid patches using mean, median, median absolute deviation and
    valid-area coverage.

Initial implementation should expose thresholds as options and record them in
reports. The frequency search band must be configurable and validated; do not
silently hard-code a biological interpretation into thresholds.

### 4.3 Output semantics

- `ridge_frequency_cycles_per_px`: always the primary scale-independent value.
- `ridge_frequency_cycles_per_mm`: populated only when valid PPI is supplied.
- `ridge_orientation_deg`: ridge-axis tangent angle, range [0, 180).
- `confidence`: algorithmic patch-quality indicator in [0, 1], not a
  probability of identity, health or biological state.
- `valid_area_fraction`: proportion of the analysed ROI represented by valid
  patches.

Fingerprint image quality is a separate concern from spatial-frequency
extraction. NIST NFIQ 2 is an appropriate optional reference for quality scoring
of supported 500 PPI optical/ink plain-impression fingerprints; it implements
features associated with ISO/IEC 29794-4:2024. It must not be treated as an
HBME frequency estimator or as a measure of a person's biological vibration.
See References [1]-[3].

## 5. Mechanical vibration pipeline

### 5.1 Input contract

Phase 1 imports a CSV file containing a uniformly sampled time series. The
canonical in-memory representation is sample-major interleaved `double`
acceleration values in m/s^2, with one to three channels.

Example CSV:

```csv
time_s,ax_m_s2,ay_m_s2,az_m_s2
0.000,0.012,-0.008,0.031
0.001,0.014,-0.009,0.030
0.002,0.013,-0.008,0.032
```

If the source sensor records `g`, convert to m/s^2 using the documented standard
gravity constant and record the conversion in the manifest. Do not mix g and
m/s^2 values within one series. Reject NaN/Inf, non-monotonic timestamps,
missing samples and unapproved sampling jitter in Phase 1; resampling is a
later feature and must be explicit.

### 5.2 Required acquisition metadata

Every recording should have a sidecar JSON manifest recording:

- Schema version and pseudonymous experiment / subject identifiers.
- Consent and research-protocol reference (no participant name or contact
  details in the analysis dataset).
- Sensor manufacturer/model, sensor identifier token, axis configuration and
  calibration date/reference.
- Units, scale factors and offsets used to obtain m/s^2.
- Sample rate, analogue anti-alias filter/cutoff and sensor bandwidth.
- Mounting method, body-site code, orientation, attachment material and any
  contact-force/preload procedure.
- Recording duration, capture timestamp and any exclusions or interruptions.
- Software version and analysis configuration.

Accelerometer mounting can materially affect measured frequency response.
The mounting method and sensor alignment must therefore be part of the
measurement record; ISO 5348:2021 describes relevant mounting considerations
for contacting vibration transducers. See Reference [4].

### 5.3 Processing stages

1. Validate sample count, channel count, sample rate, finite values and
   configured limits.
2. Confirm that samples are calibrated to m/s^2.
3. Validate monotonic, approximately uniform acquisition timestamps in the
   import layer.
4. Divide each channel into overlapping segments.
5. Remove mean or linear trend according to configuration.
6. Apply Hann (default), Hamming or rectangular window.
7. Compute FFT and correctly normalized one-sided periodogram.
8. Average per-bin periodograms across segments to produce Welch PSD.
9. Calculate RMS, peak absolute acceleration and crest factor.
10. Locate the dominant in-band PSD peak and preserve the full PSD array.

The default Welch overlap is 50%. Segment length is configurable and must be
reported because it controls frequency resolution (`delta_f = fs / N`). The
Nyquist frequency is `fs / 2`. A frequency bin is not a guarantee that the
sensor itself has a flat response at that frequency.

### 5.4 Outputs

- Frequency axis in Hz.
- PSD per channel in (m/s^2)^2/Hz.
- RMS acceleration and peak absolute acceleration in m/s^2.
- Crest factor (dimensionless).
- Dominant in-band PSD peak in Hz and PSD units.
- Segment count, segment length, overlap/hop and frequency resolution.

Do not label the output as EEG, brainwave, autonomic state or organ resonance.
It is a measurement of mechanical acceleration at a specific sensor location
under documented mounting conditions.

## 6. Public C11 API

The proposed API is in `include/hbme/hbme.h`.

### 6.1 API design principles

- C11 declarations only; no C++ types or implementation dependencies.
- Opaque `hbme_context_t` owns backend plans and reusable workspace.
- Input buffers are borrowed and never freed or modified by HBME.
- Output result arrays are owned by the result and freed by the matching
  `*_result_destroy()` call.
- `struct_size` fields allow future struct extension.
- Optional `hbme_error_t` is caller-owned; no global error state.
- API values carry physical units in field names and comments.
- File decoding and CLI argument parsing are outside the public analysis API.

### 6.2 Core API

```c
void hbme_context_config_init(hbme_context_config_t *config);
hbme_status_t hbme_context_create(
    const hbme_context_config_t *config,
    hbme_context_t **out_context,
    hbme_error_t *error);
void hbme_context_destroy(hbme_context_t *context);
const char *hbme_version_string(void);
const char *hbme_status_string(hbme_status_t status);
```

### 6.3 Fingerprint API

```c
void hbme_fp_options_init(hbme_fp_options_t *options);
hbme_status_t hbme_fp_analyze(
    hbme_context_t *context,
    const hbme_gray8_image_t *image,
    const hbme_fp_options_t *options,
    hbme_fp_result_t *out_result,
    hbme_error_t *error);
void hbme_fp_result_destroy(hbme_fp_result_t *result);
```

### 6.4 Vibration API

```c
void hbme_vib_options_init(hbme_vib_options_t *options);
hbme_status_t hbme_vib_analyze(
    hbme_context_t *context,
    const hbme_vib_signal_t *signal,
    const hbme_vib_options_t *options,
    hbme_vib_result_t *out_result,
    hbme_error_t *error);
void hbme_vib_result_destroy(hbme_vib_result_t *result);
```

### 6.5 API contracts to enforce

- All init functions zero and default their structures.
- Analysis functions initialise the output result before work begins.
- On failure, the output remains safely destroyable and contains no leaked
  partial result.
- `hbme_context_destroy(NULL)` and result-destroy on a zero-initialised result
  are safe no-ops.
- A context must not be used concurrently in Phase 1. Independent contexts may
  be used by independent threads after tests confirm no shared global state.
- Every numerical output must be finite or represented as an explicit invalid
  feature flag; do not use undocumented sentinel values.
- Reject unsupported struct sizes and invalid enum values with a precise status.

## 7. Repository structure

```text
hbme/
├── CMakeLists.txt
├── CMakePresets.json
├── README.md
├── LICENSE
├── NOTICE
├── .gitignore
├── docs/
│   ├── TECHNICAL_SPECIFICATION.md
│   ├── PHASE_1_IMPLEMENTATION_PLAN.md
│   ├── scientific-scope.md
│   ├── data-contracts.md
│   └── validation-protocol.md
├── include/hbme/
│   └── hbme.h
├── src/
│   ├── core/
│   │   ├── context.c
│   │   ├── error.c
│   │   ├── version.c
│   │   └── checked_math.c
│   ├── fft/
│   │   ├── fft_backend.h
│   │   └── kissfft_backend.c
│   ├── image/
│   │   ├── image_validate.c
│   │   ├── grayscale.c
│   │   ├── segmentation.c
│   │   ├── patch.c
│   │   ├── fft2d.c
│   │   └── ridge_features.c
│   ├── signal/
│   │   ├── signal_validate.c
│   │   ├── detrend.c
│   │   ├── window.c
│   │   ├── welch.c
│   │   ├── spectrum.c
│   │   └── statistics.c
│   ├── io/
│   │   ├── png_reader.c
│   │   ├── pgm_reader.c
│   │   ├── csv_reader.c
│   │   ├── json_writer.c
│   │   └── csv_writer.c
│   └── cli/
│       ├── main.c
│       ├── command_fp.c
│       ├── command_vib.c
│       └── command_info.c
├── apps/
│   └── hbme-cli/
├── tests/
│   ├── unit/
│   ├── integration/
│   ├── fixtures/generated/
│   └── regression/
├── tools/
│   └── python/
│       ├── compare_fft.py
│       └── plot_report.py
├── examples/
└── third_party/
    └── kissfft/
```

The public include directory must not expose internal FFT, image-decoder or
sensor-driver headers. Keep third-party dependencies pinned and record exact
versions and licences in `NOTICE`.

## 8. Dependency policy

### 8.1 Required / preferred

- CMake 3.18 or newer for the initial build system.
- A C11 compiler (GCC or Clang on Linux initially).
- KissFFT as the first FFT backend; it is a small C FFT implementation under
  BSD-3-Clause. Keep it behind `fft_backend.h` so it can be replaced without
  public API changes. See References [5]-[6].
- libpng for PNG input, linked against a maintained zlib. At the time of this
  specification, libpng 1.6.59 is the current public 1.6 release and fixes
  CVE-2026-46675; use 1.6.59 or a distribution build with the corresponding
  security fix, and re-check advisories at release time. See References [7]-[8].
- PGM parser can be implemented internally with strict bounds checking.
- CSV parser can be small and internal initially; it must handle quoted fields
  or explicitly reject them with a clear error.

### 8.2 Optional

- Python 3 + NumPy/SciPy/Matplotlib for independent validation and plotting;
  never a runtime dependency of the C engine.
- NIST NFIQ 2 as a separate optional fingerprint-image quality comparator for
  supported 500 PPI optical/ink plain impressions. It is not required to compute
  HBME ridge spatial frequency.
- FFTW may be evaluated later as an optional backend, subject to licence,
  packaging and performance review. Do not couple the public ABI to it.

### 8.3 Build and quality gates

Recommended GCC/Clang flags:

`-std=c11 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wstrict-prototypes`

Test configurations:

- AddressSanitizer and UndefinedBehaviorSanitizer.
- Debug and optimized builds.
- CTest-based automated tests.
- Static analysis (clang-tidy or compiler analyzer) as the codebase grows.
- No unbounded allocations from image dimensions or CSV-declared sample counts.

## 9. Data format and privacy

### 9.1 Dataset layout

Use a directory-based, human-inspectable format in Phase 1. Do not invent a
custom binary container before the data model is stable.

```text
study_001/
├── manifest.json
├── fingerprint/
│   ├── sample_0001.png
│   └── sample_0001.analysis.json
└── vibration/
    ├── sample_0001.csv
    └── sample_0001.analysis.json
```

### 9.2 Manifest requirements

A versioned `manifest.json` should identify the study and acquisition protocol,
not the participant's civil identity. Use pseudonymous subject codes and
separate consent records from research measurements. Record software version,
input checksum, sensor/calibration metadata, sampling metadata, mounting
protocol and processing options.

### 9.3 Privacy safeguards

Fingerprint images are sensitive biometric data even when the first version
only measures spatial texture. Therefore:

- Store datasets locally by default; no automatic cloud upload or telemetry.
- Use pseudonymous subject IDs; keep the re-identification key outside the
  analysis dataset.
- Obtain informed consent and define purpose, access, retention and deletion
  before collecting human measurements.
- Encrypt storage or the host volume where datasets are retained.
- Restrict raw sample access; use synthetic data for development and public
  demonstrations.
- Do not add identity matching or identity search to this project scope.
- Treat exports and plots as potentially sensitive if they reveal raw images
  or participant-linked measurements.

Obtain appropriate institutional and local legal/privacy review before
collecting or processing identifiable human biometric measurements.

## 10. Validation and scientific acceptance

### 10.1 Fingerprint pipeline tests

Generate synthetic sinusoidal/ridge-like images with known spatial frequency,
orientation, contrast and noise. Include rotated patterns, multiple regions,
blank areas, low-contrast areas and boundary cases.

Acceptance targets for the clean synthetic test set:

- Dominant spatial frequency within one FFT frequency bin of ground truth.
- Ridge orientation within 3 degrees for sufficiently strong synthetic peaks.
- Correct cycles/pixel to cycles/mm conversion when PPI is known.
- No cycles/mm result when PPI is absent.
- Blank/low-contrast patches rejected rather than assigned fabricated peaks.
- Repeatable aggregate output for repeat runs.

These are engineering gates for synthetic fixtures, not claims about real-world
fingerprint performance. Real fingerprint validation requires a separately
curated, licensed/consented dataset and documented acquisition quality.

### 10.2 Vibration pipeline tests

Generate calibrated one- and three-axis signals with known sine-wave content,
mixtures, offsets, drift and noise.

Acceptance targets:

- Frequency peak within one PSD bin of the known frequency.
- Correct Nyquist and frequency-bin calculations.
- RMS amplitude within 3% on coherent, clean synthetic sine tests with the
  matching window and normalization.
- Correct unit labels and PSD dimensions.
- Mean removal suppresses DC as expected; linear detrending suppresses a
  synthetic linear trend without suppressing the test tone materially.
- Invalid sample rates, insufficient frames, NaN/Inf, invalid channels and
  unsupported options fail safely.

The synthetic tests validate software mathematics, not sensor accuracy.
Sensor calibration and mounting require separate reference-instrument tests.

### 10.3 Cross-domain claims

Phase 1 must produce separate outputs. It must not report that a fingerprint
predicts a mechanical vibration frequency. If a future study tests an
association, it must use pre-registered hypotheses, repeated measurements,
confounder control, adequate sample size, independent validation and suitable
statistical review.

## 11. CLI contract

Proposed commands:

```sh
hbme info

hbme fingerprint analyze \
  --input data/fingerprint/sample_0001.png \
  --ppi-x 500 --ppi-y 500 \
  --patch-size 64 --patch-step 32 \
  --json out/fingerprint_0001.json \
  --csv out/fingerprint_0001_patches.csv

hbme vibration analyze \
  --input data/vibration/sample_0001.csv \
  --sample-rate 1000 \
  --units m/s2 \
  --channels ax,ay,az \
  --segment-length 2048 --overlap 0.5 \
  --json out/vibration_0001.json \
  --csv out/vibration_0001_psd.csv
```

The commands are proposed interfaces, not implemented in this package.
Options and metadata must be written to the report so another researcher can
reproduce the analysis. The CLI must exit non-zero on invalid data or failed
analysis and must never silently assume missing calibration metadata.

## 12. Release gates

Phase 1 is complete only when:

1. Both file-based pipelines run end-to-end on synthetic fixtures.
2. Numerical tests meet the stated acceptance criteria.
3. Input validation and resource limits are covered by negative tests.
4. Debug, optimized, ASan and UBSan builds pass.
5. Output JSON/CSV includes units, sample/image scale, algorithm parameters
   and software version.
6. The scientific-scope document and report language contain no unsupported
   brainwave, diagnostic or cross-domain equivalence claims.
7. Raw data remains local and no participant data is uploaded automatically.

## References

[1] NIST, **NFIQ 2**, software overview and supported use (500 PPI optical/ink
plain-impression fingerprint image quality):
https://www.nist.gov/services-resources/software/nfiq-2

[2] NIST, **NFIQ 2 documentation**, API and ISO/IEC 29794-4 quality features:
https://pages.nist.gov/NFIQ2/docs/v2.3.0/

[3] NIST, **NIST Fingerprint Image Quality 2**, NISTIR 8382 (2021):
https://doi.org/10.6028/NIST.IR.8382

[4] ISO, **ISO 5348:2021 — Mechanical vibration and shock: Mechanical mounting
of accelerometers** (reviewed and confirmed in 2026):
https://www.iso.org/standard/78160.html

[5] KissFFT project, FFT library overview and usage:
https://github.com/mborgerding/kissfft

[6] KissFFT, BSD-3-Clause licence:
https://github.com/mborgerding/kissfft/blob/master/COPYING

[7] libpng, official project home and current release/security notes:
https://www.libpng.org/pub/png/libpng.html

[8] libpng security advisory, CVE-2026-46675; fixed in 1.6.59:
https://github.com/pnggroup/libpng/security/advisories/GHSA-qvg3-h654-xq3j
