#!/usr/bin/env bash
set -euo pipefail

HBME_BIN="${1:-build/release/hbme}"
FIXTURES_DIR="${2:-tests/fixtures/generated}"
OUT_DIR="$(mktemp -d -t hbme_demo_XXXXXX)"
trap 'rm -rf "$OUT_DIR"' EXIT

if [[ ! -x "$HBME_BIN" ]]; then
    echo "Error: hbme executable not found at '$HBME_BIN'" >&2
    exit 1
fi

if [[ ! -f "$FIXTURES_DIR/fp_grating_37deg_500ppi.png" ]]; then
    python3 tools/python/generate_fixtures.py --out "$FIXTURES_DIR"
fi

echo "=== hbme info ==="
"$HBME_BIN" info

echo "=== Fingerprint spatial analysis (500 PPI synthetic grating) ==="
"$HBME_BIN" fingerprint analyze \
    --input "$FIXTURES_DIR/fp_grating_37deg_500ppi.png" \
    --ppi-x 500 --ppi-y 500 \
    --patch-size 64 --patch-step 32 \
    --json "$OUT_DIR/fp_report.json" \
    --csv "$OUT_DIR/fp_patches.csv"

echo "=== Mechanical vibration analysis (3-axis synthetic CSV) ==="
"$HBME_BIN" vibration analyze \
    --input "$FIXTURES_DIR/vib_3axis_m_s2.csv" \
    --sample-rate 1000 \
    --units m/s2 \
    --channels ax,ay,az \
    --segment-length 1024 \
    --json "$OUT_DIR/vib_report.json" \
    --csv "$OUT_DIR/vib_psd.csv"

python3 - "$OUT_DIR/fp_report.json" "$OUT_DIR/vib_report.json" <<'PY'
import json, sys
fp = json.loads(open(sys.argv[1], encoding="utf-8").read())
vib = json.loads(open(sys.argv[2], encoding="utf-8").read())
print("FP summary:", fp["summary"]["mean_ridge_frequency_cycles_per_mm"], "cycles/mm,",
      "valid_area:", fp["summary"]["valid_area_percent"], "%")
print("VIB summary: df =", vib["summary"]["frequency_resolution_hz"], "Hz,",
      "peaks =", [round(c["dominant_frequency_hz"], 3) for c in vib["channels"]], "Hz")
PY
echo "Phase 1 demo completed successfully."
