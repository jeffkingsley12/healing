#!/usr/bin/env python3
"""Optional Matplotlib plotter for HBME JSON reports (separate domains)."""

from __future__ import annotations

import argparse
import json
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np


def plot_fingerprint(report: dict, out_path: Path) -> None:
    patches = [p for p in report["patches"] if p["valid"]]
    use_mm = bool(report["summary"]["physical_scale_available"])
    unit = "cycles/mm" if use_mm else "cycles/pixel"
    key = "ridge_frequency_cycles_per_mm" if use_mm else "ridge_frequency_cycles_per_px"

    fig, axes = plt.subplots(1, 2, figsize=(10, 4))
    if patches:
        freqs = [p[key] for p in patches]
        angles = [p["ridge_orientation_deg"] for p in patches]
        axes[0].hist(freqs, bins=min(12, max(5, len(freqs))), edgecolor="black")
        axes[0].set_title(f"Ridge Spatial Frequency ({unit})")
        axes[0].set_xlabel(unit)
        axes[0].set_ylabel("Valid patch count")

        axes[1].hist(angles, bins=18, range=(0, 180), edgecolor="black")
        axes[1].set_title("Ridge Tangent Orientation")
        axes[1].set_xlabel("Degrees [0, 180)")
        axes[1].set_ylabel("Valid patch count")
    else:
        for ax in axes:
            ax.text(0.5, 0.5, "No valid patches", ha="center", va="center")

    fig.suptitle(f"HBME Fingerprint Report ({Path(report['input']['path']).name})")
    fig.tight_layout()
    fig.savefig(out_path, dpi=150)
    plt.close(fig)


def plot_vibration(report: dict, out_path: Path) -> None:
    freqs = np.asarray(report["frequency_hz"], dtype=np.float64)
    fig, ax = plt.subplots(figsize=(9, 4.5))
    for ch in report["channels"]:
        psd = np.asarray(ch["psd_m_s4_per_hz"], dtype=np.float64)
        ax.semilogy(freqs, np.maximum(psd, 1e-20), label=f"{ch['name']} (peak {ch['dominant_frequency_hz']:.2f} Hz)")
    ax.set_title(f"HBME Mechanical Vibration Welch PSD ({Path(report['input']['path']).name})")
    ax.set_xlabel("Temporal Frequency (Hz)")
    ax.set_ylabel("PSD ((m/s²)^2 / Hz)")
    ax.grid(True, which="both", alpha=0.3)
    ax.legend()
    fig.tight_layout()
    fig.savefig(out_path, dpi=150)
    plt.close(fig)


def main() -> None:
    parser = argparse.ArgumentParser(description="Plot an HBME fingerprint or vibration JSON report.")
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()

    report = json.loads(args.report.read_text(encoding="utf-8"))
    schema = report.get("schema", "")
    if schema.startswith("hbme.fingerprint."):
        plot_fingerprint(report, args.out)
    elif schema.startswith("hbme.vibration."):
        plot_vibration(report, args.out)
    else:
        raise ValueError(f"Unsupported report schema: {schema}")
    print(f"Wrote plot to {args.out}")


if __name__ == "__main__":
    main()
