# HBME — Human Biofrequency Mapping Engine (v0.1.0)

HBME is a modular, local-first ISO C11 scientific signal-processing library and
CLI for two **independent** offline measurement pipelines:

1. **Fingerprint Spatial Analysis (FSA)** — ridge spacing (`cycles/pixel`, and
   `cycles/mm` when scanner PPI is explicitly known), ridge tangent orientation
   (`[0, 180)` deg), peak contrast (`dB`), patch confidence (`[0, 1]`), and
   valid-area coverage.
2. **Physical Vibration Analysis (PVA)** — calibrated acceleration statistics
   (`m/s^2`, peak, crest factor) and Welch Power Spectral Density
   (`(m/s^2)^2/Hz`) over temporal frequency (`Hz`).

The two pipelines share numerical infrastructure and reporting conventions, but
treat spatial frequency (`cycles/mm`) and temporal frequency (`Hz`) as distinct
physical quantities. No identity matching, medical diagnosis, brainwave
inference, or cross-domain composite scoring is performed.

## Build & Test

Using CMake presets (`debug`, `release`, `asan-ubsan`):

```sh
cmake --preset release
cmake --build --preset release
ctest --preset release --output-on-failure
```

For sanitizer verification:

```sh
cmake --preset asan-ubsan
cmake --build --preset asan-ubsan
ctest --preset asan-ubsan --output-on-failure
```

## Desktop GUI Workstation

A thin Tkinter + Matplotlib graphical front-end wraps the `hbme` CLI (keeping
the C11 scientific engine completely free of GUI dependencies):

```sh
python3 apps/hbme-gui/hbme_gui.py
```

Tabs: **Fingerprint** (ridge orientation & spatial-frequency plot), **Vibration**
(Welch PSD & quality metrics), **Sound & Vibration Synth** (`warm-bowl`,
`breath-pad`, `pink-rain`, `binaural`, `sine`, `smooth-pulse`, live playback &
waveform/spectrum plots), and **About**.

## CLI Usage

```sh
./build/release/hbme info

./build/release/hbme fingerprint analyze \
  --input tests/fixtures/generated/fp_grating_37deg_500ppi.png \
  --ppi-x 500 --ppi-y 500 \
  --patch-size 64 --patch-step 32 \
  --manifest tests/fixtures/generated/manifest_fp_sample.json \
  --json fp_report.json --csv fp_patches.csv

./build/release/hbme vibration analyze \
  --input tests/fixtures/generated/vib_3axis_m_s2.csv \
  --sample-rate 1000 --units m/s2 \
  --channels ax,ay,az --segment-length 1024 \
  --manifest tests/fixtures/generated/manifest_vib_sample.json \
  --json vib_report.json --csv vib_psd.csv

./build/release/hbme vibration calibrate-check \
  --input tests/fixtures/generated/vib_static_cal_ok.csv \
  --sample-rate 100 --units m/s2

./build/release/hbme experiment repeatability \
  --metric fp_freq_mm --inputs fp1.json,fp2.json,fp3.json

./build/release/hbme experiment compare \
  --x-reports fp1.json,fp2.json,fp3.json --x-metric fp_freq_mm \
  --y-reports v1.json,v2.json,v3.json --y-metric vib_peak_hz

# Sound wave & mechanical vibration drive synthesis (offline WAV/CSV)
./build/release/hbme synth vibration \
  --from-vib-report vib_report.json --duration 3 --amplitude 0.5 \
  --wav vib_drive.wav --csv vib_drive.csv --json vib_synth.json

./build/release/hbme synth sound \
  --from-vib-report vib_report.json --duration 3 --amplitude 0.5 \
  --wav vib_sound.wav --json vib_sound_synth.json

# Fingerprint spatial frequency (cycles/mm) -> Hz requires explicit scan velocity (mm/s)
./build/release/hbme synth sound \
  --from-fp-report fp_report.json --scan-velocity-mm-s 100 \
  --duration 3 --amplitude 0.5 --wav fp_mapped_sound.wav
```

## Python Verification & Plotting (Optional)

```sh
python3 tools/python/generate_fixtures.py --out tests/fixtures/generated
python3 tools/python/compare_fft.py --hbme build/asan-ubsan/hbme --fixtures tests/fixtures/generated
bash examples/run_phase1_demo.sh build/release/hbme
```

## Documentation

- [Technical Specification](docs/TECHNICAL_SPECIFICATION.md)
- [Phase 1 Implementation Plan](docs/PHASE_1_IMPLEMENTATION_PLAN.md)
- [Phase 2 Validation Plan](docs/PHASE_2_VALIDATION_PLAN.md)
- [Scientific Scope](docs/scientific-scope.md)
- [Data Contracts](docs/data-contracts.md)
- [Validation Protocol](docs/validation-protocol.md)
- [Third-Party Notices](NOTICE)
