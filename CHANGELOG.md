# Changelog

All notable changes to the HBME engine and workstation are recorded here.
Note: The public C11 ABI in `include/hbme/hbme.h` remains frozen at `v0.1.0`.

## Unreleased

### Fixed (Experiment & Metadata Robustness)
- `hbme_experiment_repeatability` and cross-modal Pearson correlation now compute on values scaled by an exact power of two. Results are bit-identical for ordinary data, but no longer overflow or underflow at extreme magnitudes (`1e308`, `1e±200`). Repeatability returns `HBME_ERR_NUMERIC_FAILURE` instead of `HBME_OK` when a summary statistic (e.g. `range` of `{-1e308, 1e308}`) is not representable.
- Cross-modal comparison tells apart a constant series (`... series is constant`) from a result that cannot be represented in a double.
- `cv_percent` NaN criterion is now scale-free: `|mean| <= n * DBL_EPSILON * max|x|` (previously the absolute, unit-dependent `|mean| <= 1e-12`).
- Overlong `unit`, labels and units are rejected with `HBME_ERR_INVALID_ARGUMENT` instead of being silently truncated.
- `hbme_metadata_validate` checks NUL termination of **every** fixed-size string field (including `mounting_method`, `calibration_ref`). `subject_id` uses explicit ASCII ranges, not the locale-dependent `isalnum`.
- Axial (mod 180°) semantics of angular repeatability are now documented, and the small-resultant error message is more accurate.
- `hbme_error_set` has printf format checking on GCC/Clang.

## v0.1.1 — 2026-12-20

Correctness, safety, and numerical-integrity patch release over the `v0.1.0` baseline.
Phase 2 measurements should reference `v0.1.1` as the numerical baseline.

### Changed (Numerical & Behavioral Baseline)
- **Vibration DC-offset flat-signal and dropout detection** (`src/core/hbme_quality.c`):
  - Switched `var_sig` and second-difference `dvar` to two-pass variance to avoid catastrophic cancellation on signals carrying a DC offset (e.g., `9.81` m/s² gravity).
  - Replaced single-pass block variance in the 16-sample dropout check with exact min/max range (`hi - lo < 1e-9`).
  - Constant DC-offset channels (e.g., `9.81`, `3.3333333333`) now reliably trigger `HBME_VIB_QUAL_LOW_SIGNAL` and `REJECT`.
- **No invented quality or repeatability metrics**:
  - `hbme_fp_quality_t.orientation_continuity` is now `NAN` (JSON `null`, GUI `N/A`) when there are no adjacent foreground block pairs or the image is smaller than `16×16` px (previously fell back to `mean_coh` or `1.0`). Quality score guards `NAN` with `0.0`.
  - `hbme_vib_channel_quality_t.estimated_snr_db` is now `NAN` (JSON `null`) on low-signal / constant channels (previously `0.0`).
  - `hbme_repeatability_result_t.cv_percent` is `NAN` (JSON `null`) when `|mean| <= 1e-12` (previously `0.0`).
- **Experiment and metadata hardening** (`src/core/hbme_experiment.c`, `src/core/hbme_metadata.c`):
  - `hbme_experiment_angular_repeatability` returns `HBME_ERR_NUMERIC_FAILURE` when resultant length `R < 1e-12` (uniformly spread / opposing axial angles).
  - Pearson correlation uses an exact constant-series check rather than scale-dependent `denom <= 1e-18`, fixing tiny-scale signals (e.g., `1e-6`).
  - Checked `malloc` arithmetic with `hbme_checked_mul_size` across `hbme_experiment.c` and `hbme_quality.c`.
  - Exact leap-year calendar validation for ISO-8601 UTC dates, NUL-termination guards via `memchr`, and `[A-Za-z0-9_-]` enforcement for pseudonymous `subject_id`.

### Security & Safety
- **PNG `setjmp`/`longjmp` safety** (`src/io/png_reader.c`):
  - Qualified `st` as `volatile hbme_status_t` so its value across `setjmp`/`longjmp` is well-defined per ISO C11 §7.13.2.1.
  - Removed pre-`setjmp` `ppi_x`/`ppi_y` locals and queried `png_get_pHYs` after `png_read_end` completes.
  - Added `hbme_checked_mul_size` check for `row_ptrs` allocation.
  - Resolved GCC `-Wclobbered` warnings in `release` builds; all presets build with 0 warnings.
  - Added truncated-`IDAT` PNG regression test in `tests/integration/test_io_and_cli.c` exercising cleanup after `longjmp` under ASan/LSan.
- **Host `libpng` CVE-2026-46675 check** (`CMakeLists.txt`):
  - Accepts `libpng >= 1.6.59` or Debian 13 `libpng16-16t64 >= 1.6.48-1+deb13u6` (verified backport).

### Added
- Archimedean spiral whorl fixture (`fp_archimedean_spiral_500ppi.png`) in `tools/python/generate_fixtures.py` and analytical wavevector cross-validation in `tools/python/compare_fft.py`.
- Virtual sliding-finger tactile transducer simulator (`tools/python/tactile_sim.py`), cross-validation in `compare_fft.py`, and desktop GUI integration (`apps/hbme-gui/hbme_gui.py`).

### Deferred
- Optional `lsb_m_s2` parameter for quantization-aware dropout detection, unknown full-scale clipping refinement, heuristic quality threshold tuning, and six-position accelerometer calibration remain deferred pending real Phase 2 sensor/image datasets.

## v0.1.0 — 2026-12-20

Initial frozen C11 API and offline scientific signal-processing baseline:
- Core engine, KissFFT 131.2.0 backend, Fingerprint Spatial Analysis (FSA), Physical Vibration Analysis (PVA), CLI, I/O, Python/SciPy cross-validation, and Phase 2 additive headers (`hbme_metadata.h`, `hbme_quality.h`, `hbme_experiment.h`, `hbme_synth.h`).
