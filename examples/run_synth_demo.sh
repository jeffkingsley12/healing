#!/usr/bin/env bash
set -euo pipefail

HBME_BIN="${1:-build/release/hbme}"
FIXTURES_DIR="${2:-tests/fixtures/generated}"
OUT_DIR="${3:-$(mktemp -d -t hbme_synth_XXXXXX)}"
mkdir -p "$OUT_DIR"

if [[ ! -x "$HBME_BIN" ]]; then
    echo "Error: hbme executable not found at '$HBME_BIN'" >&2
    exit 1
fi

if [[ ! -f "$FIXTURES_DIR/vib_3axis_m_s2.csv" ]]; then
    python3 tools/python/generate_fixtures.py --out "$FIXTURES_DIR"
fi

echo "=== 1. Analyze vibration CSV ==="
"$HBME_BIN" vibration analyze \
    --input "$FIXTURES_DIR/vib_3axis_m_s2.csv" \
    --sample-rate 1000 --units m/s2 --channels ax,ay,az --segment-length 1024 \
    --json "$OUT_DIR/vib_report.json"

echo "=== 2. Synthesize vibration drive WAV + CSV from vibration report (direct Hz) ==="
"$HBME_BIN" synth vibration \
    --from-vib-report "$OUT_DIR/vib_report.json" \
    --duration 2.0 --amplitude 0.5 \
    --wav "$OUT_DIR/vib_drive.wav" \
    --csv "$OUT_DIR/vib_drive.csv" \
    --json "$OUT_DIR/vib_synth.json"

echo "=== 3. Synthesize sound wave WAV from vibration report (direct Hz) ==="
"$HBME_BIN" synth sound \
    --from-vib-report "$OUT_DIR/vib_report.json" \
    --duration 2.0 --amplitude 0.5 \
    --wav "$OUT_DIR/vib_sound.wav" \
    --json "$OUT_DIR/vib_sound_synth.json"

echo "=== 4. Analyze fingerprint PNG and map to tactile/sound WAV via explicit scan velocity ==="
"$HBME_BIN" fingerprint analyze \
    --input "$FIXTURES_DIR/fp_grating_37deg_500ppi.png" \
    --ppi-x 500 --ppi-y 500 \
    --json "$OUT_DIR/fp_report.json"

"$HBME_BIN" synth sound \
    --from-fp-report "$OUT_DIR/fp_report.json" \
    --scan-velocity-mm-s 100 \
    --duration 2.0 --amplitude 0.5 \
    --wav "$OUT_DIR/fp_mapped_sound.wav" \
    --json "$OUT_DIR/fp_sound_synth.json"

echo "Generated synthesis outputs in $OUT_DIR:"
ls -lh "$OUT_DIR"/*.wav "$OUT_DIR"/*.csv "$OUT_DIR"/*.json
