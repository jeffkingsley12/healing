#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PY="/usr/local/bin/python3"
if [[ ! -x "$PY" ]]; then
    PY="$(command -v python3)"
fi
exec "$PY" "$SCRIPT_DIR/apps/hbme-gui/hbme_gui.py" "$@"
