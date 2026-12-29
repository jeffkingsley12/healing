# HBME Validation Protocol

## Automated C Test Suite (CTest)

- `test_core` — version/status strings, context lifecycle, struct-size checks,
  checked arithmetic, resource limit enforcement, safe destroy semantics.
- `test_fft` — 1D complex FFT roundtrip and Parseval energy, 1D real FFT
  (even and odd lengths), periodic Hann/Hamming/rectangular windows, linear
  detrending, and 2D FFT peak bins.
- `test_fingerprint` — 8 rotated synthetic gratings (0°–150°), 500/1000 PPI
  scale conversion, unknown-PPI omission, blank/half-blank patch rejection,
  determinism, and negative argument checks.
- `test_vibration` — 3-axis synthetic tones (on-bin and off-bin), DC offset
  mean removal, linear drift removal, band-limited peak selection, odd segment
  lengths, all window types, determinism, and negative checks (`NaN`/`Inf`,
  invalid channels/rate/segment/enums).
- `test_io_and_cli` — PGM P5/P2 readers, CSV reader (`m/s2` and `g`), rejection
  of quoted CSV / jitter / non-monotonic timestamps / `NaN` / truncated files,
  SHA-256 KAT, and JSON omission of `cycles_per_mm` when scale is unknown.
- `test_regression` — pinned deterministic synthetic fixtures for both pipelines.
- `test_phase2_subsystems` — metadata provenance validation, spatial/time-domain
  quality scoring, analytical curved-whorl ridge accuracy, static 3-axis gravity
  calibration check, repeatability/axial circular stats, and cross-modal
  correlation safeguards.
- `api_example` — standalone consumer build against public `hbme/hbme.h`.

## Independent Python Verification

```sh
python3 tools/python/generate_fixtures.py --out tests/fixtures/generated
python3 tools/python/compare_fft.py --hbme build/asan-ubsan/hbme --fixtures tests/fixtures/generated
```

Verifies straight gratings, curved whorl & arch fixtures against analytical
local frequency (<= 1 FFT bin) and orientation (median <= 3°), full Welch PSD
arrays against `scipy.signal.welch` (relative error < `1e-6`), independent
quality grades, manifest validation, static 3-axis `calibrate-check`,
`experiment repeatability` / `experiment compare`, negative CLI exit codes,
byte-for-byte JSON determinism, and absence of unsupported scientific claims.
