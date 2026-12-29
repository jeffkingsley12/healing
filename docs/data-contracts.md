# HBME Data Contracts (v0.1)

## Fingerprint Images

- **Formats**: 8-bit binary PGM (`P5`), 8-bit ASCII PGM (`P2`), and PNG
  (decoded to canonical 8-bit grayscale via `libpng`).
- **Physical Scale**: `cycles_per_mm = cycles_per_pixel * ppi / 25.4`. If PPI is
  absent (`0`), `physical_scale_available` is `false` and `*_cycles_per_mm`
  fields are omitted from JSON reports and left blank in CSV exports.
- **Orientation Convention**: Ridge tangent angle measured clockwise from the
  `+x` axis in image coordinates (`+x` right, `+y` down), wrapped to `[0, 180)`
  degrees (`0` deg = horizontal ridges, `90` deg = vertical ridges).
- **Report Schema**: `hbme.fingerprint.report.v0.1` (includes software version,
  FFT backend, input SHA-256 checksum, scale source, analysis options, summary
  mean/median/MAD, and per-patch features).

## Vibration Time Series

- **Format**: Unquoted CSV with header line, strictly monotonic timestamp column
  (default `time_s`), and 1–3 acceleration columns.
- **Units**: Caller must explicitly pass `--units m/s2` (factor `1.0`) or
  `--units g` (factor `9.80665`). Quoted fields, `NaN`/`Inf`, missing cells,
  non-monotonic timestamps, and sampling interval jitter > 1% are rejected.
- **Report Schema**: `hbme.vibration.report.v0.1` (includes software version,
  FFT backend, input SHA-256 checksum, source units and conversion factor,
  Welch parameters, frequency axis in `Hz`, per-channel PSD in `(m/s^2)^2/Hz`,
  and summary acceleration statistics).

## Privacy and Local-First Handling

- All processing is local and offline; no network calls or telemetry exist.
- Use synthetic datasets for development and automated testing.
- Research datasets should store pseudonymous subject IDs and separate consent
  records outside analysis folders, with encryption at rest.
