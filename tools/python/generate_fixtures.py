#!/usr/bin/env python3
"""Generate synthetic fingerprint and vibration test fixtures for HBME Phase 1.

All fixtures are strictly synthetic mathematical test signals/images.
No human biometric or sensor recordings are included.
"""

from __future__ import annotations

import argparse
import json
import math
from pathlib import Path

import numpy as np
from PIL import Image


def make_grating(
    width: int,
    height: int,
    freq_cyc_per_px: float,
    angle_deg: float,
    contrast_amp: float = 80.0,
    noise_std: float = 0.0,
    rng: np.random.Generator | None = None,
) -> np.ndarray:
    """Create 8-bit grayscale sinusoidal ridge grating.

    Orientation convention matches HBME:
    ridge tangent angle clockwise from +x in image coordinates (+y down).
    """
    rad = math.radians(angle_deg)
    fx = freq_cyc_per_px * math.sin(rad)
    fy = -freq_cyc_per_px * math.cos(rad)
    y, x = np.mgrid[0:height, 0:width]
    img = 128.0 + contrast_amp * np.cos(2.0 * math.pi * (fx * x + fy * y))
    if noise_std > 0.0 and rng is not None:
        img = img + rng.normal(0.0, noise_std, size=img.shape)
    return np.clip(np.rint(img), 0, 255).astype(np.uint8)


def write_pgm_p5(path: Path, arr: np.ndarray) -> None:
    h, w = arr.shape
    with path.open("wb") as f:
        f.write(f"P5\n# HBME synthetic fixture\n{w} {h}\n255\n".encode("ascii"))
        f.write(arr.tobytes())


def write_png(path: Path, arr: np.ndarray, ppi: float | None = None) -> None:
    img = Image.fromarray(arr)
    if ppi is not None:
        img.save(path, format="PNG", dpi=(ppi, ppi))
    else:
        img.save(path, format="PNG")


def write_vibration_csv(
    path: Path,
    t: np.ndarray,
    columns: list[tuple[str, np.ndarray]],
) -> None:
    with path.open("w", encoding="utf-8") as f:
        header = "time_s," + ",".join(name for name, _ in columns)
        f.write(header + "\n")
        for i in range(t.shape[0]):
            vals = ",".join(f"{arr[i]:.10g}" for _, arr in columns)
            f.write(f"{t[i]:.10f},{vals}\n")


def main() -> None:
    parser = argparse.ArgumentParser(description="Generate synthetic HBME Phase 1 fixtures.")
    parser.add_argument("--out", type=Path, default=Path("tests/fixtures/generated"))
    args = parser.parse_args()

    out_dir: Path = args.out
    out_dir.mkdir(parents=True, exist_ok=True)
    rng = np.random.default_rng(20261220)

    metadata: dict[str, object] = {
        "schema": "hbme.synthetic_fixtures.v0.1",
        "fingerprints": [],
        "vibrations": [],
        "negative_cases": [],
    }
    fp_list: list[dict[str, object]] = []
    vib_list: list[dict[str, object]] = []
    neg_list: list[dict[str, object]] = []

    # 1. Clean rotated synthetic fingerprint gratings (PNG with pHYs and PGM).
    for angle, freq, ppi in [
        (0.0, 0.125, 500.0),
        (37.0, 0.11, 500.0),
        (90.0, 0.15, 500.0),
        (132.0, 0.125, 1000.0),
    ]:
        arr = make_grating(192, 192, freq, angle)
        name = f"fp_grating_{int(angle)}deg_{int(ppi)}ppi.png"
        write_png(out_dir / name, arr, ppi=ppi)
        fp_list.append({
            "file": name,
            "freq_cyc_per_px": freq,
            "angle_deg": angle,
            "ppi_x": ppi,
            "ppi_y": ppi,
            "expected_valid_fraction": 1.0,
            "source_has_phys": True,
        })

    # PGM variant without PPI (unknown scale).
    arr_noppi = make_grating(128, 128, 0.125, 60.0)
    write_pgm_p5(out_dir / "fp_unknown_scale.pgm", arr_noppi)
    fp_list.append({
        "file": "fp_unknown_scale.pgm",
        "freq_cyc_per_px": 0.125,
        "angle_deg": 60.0,
        "ppi_x": None,
        "ppi_y": None,
        "expected_valid_fraction": 1.0,
        "source_has_phys": False,
    })

    # Half blank / half ridge grating.
    arr_half = make_grating(192, 192, 0.125, 25.0)
    arr_half[:, 96:] = 210
    write_png(out_dir / "fp_half_blank.png", arr_half, ppi=500.0)
    fp_list.append({
        "file": "fp_half_blank.png",
        "freq_cyc_per_px": 0.125,
        "angle_deg": 25.0,
        "ppi_x": 500.0,
        "ppi_y": 500.0,
        "expected_valid_fraction_range": [0.1, 0.9],
        "source_has_phys": True,
    })

    # Pure blank image.
    arr_blank = np.full((128, 128), 220, dtype=np.uint8)
    write_png(out_dir / "fp_blank.png", arr_blank, ppi=500.0)
    fp_list.append({
        "file": "fp_blank.png",
        "freq_cyc_per_px": None,
        "angle_deg": None,
        "ppi_x": 500.0,
        "ppi_y": 500.0,
        "expected_valid_fraction": 0.0,
        "source_has_phys": True,
    })

    # Noisy grating.
    arr_noisy = make_grating(192, 192, 0.13, 52.0, contrast_amp=75.0, noise_std=15.0, rng=rng)
    write_png(out_dir / "fp_noisy_52deg.png", arr_noisy, ppi=500.0)
    fp_list.append({
        "file": "fp_noisy_52deg.png",
        "freq_cyc_per_px": 0.13,
        "angle_deg": 52.0,
        "ppi_x": 500.0,
        "ppi_y": 500.0,
        "expected_valid_fraction": 1.0,
        "source_has_phys": True,
    })

    # 2. Synthetic calibrated 3-axis accelerometer CSV (m/s^2).
    fs = 1000.0
    n_frames = 4096
    t = np.arange(n_frames, dtype=np.float64) / fs
    ax = 2.0 * np.sin(2.0 * math.pi * 25.0 * t)
    ay = 3.0 + 1.5 * np.sin(2.0 * math.pi * 62.5 * t)
    az = 0.001 * np.arange(n_frames, dtype=np.float64) + 0.9 * np.sin(2.0 * math.pi * 120.0 * t)
    write_vibration_csv(
        out_dir / "vib_3axis_m_s2.csv",
        t,
        [("ax_m_s2", ax), ("ay_m_s2", ay), ("az_m_s2", az)],
    )
    vib_list.append({
        "file": "vib_3axis_m_s2.csv",
        "sample_rate_hz": fs,
        "units": "m/s2",
        "channels": ["ax", "ay", "az"],
        "segment_length": 1024,
        "window": "hann",
        "detrend": "mean",
        "expected_peaks_hz": [25.0, 62.5, 120.0],
        "expected_rms_ch0": 2.0 / math.sqrt(2.0),
    })

    # 1-axis acceleration in g (must convert via 9.80665).
    ax_g = 0.25 * np.sin(2.0 * math.pi * 40.0 * t)
    write_vibration_csv(out_dir / "vib_1axis_g.csv", t, [("ax_g", ax_g)])
    vib_list.append({
        "file": "vib_1axis_g.csv",
        "sample_rate_hz": fs,
        "units": "g",
        "channels": ["ax"],
        "segment_length": 1024,
        "window": "hann",
        "detrend": "mean",
        "expected_peaks_hz": [40.0],
        "expected_rms_ch0": 0.25 * 9.80665 / math.sqrt(2.0),
    })

    # Negative fixtures.
    (out_dir / "neg_nan.csv").write_text(
        "time_s,ax_m_s2\n0.000,0.1\n0.001,NaN\n0.002,0.2\n", encoding="utf-8"
    )
    neg_list.append({"kind": "vibration", "file": "neg_nan.csv", "reason": "NaN sample"})

    (out_dir / "neg_quoted.csv").write_text(
        'time_s,"ax_m_s2"\n0.000,0.1\n0.001,0.2\n', encoding="utf-8"
    )
    neg_list.append({"kind": "vibration", "file": "neg_quoted.csv", "reason": "quoted CSV"})

    (out_dir / "neg_nonmono.csv").write_text(
        "time_s,ax_m_s2\n0.000,0.1\n0.002,0.2\n0.001,0.3\n", encoding="utf-8"
    )
    neg_list.append({"kind": "vibration", "file": "neg_nonmono.csv", "reason": "non-monotonic timestamp"})

    (out_dir / "neg_bad_image.pgm").write_bytes(b"P5\n8 8\n255\nshort")
    neg_list.append({"kind": "fingerprint", "file": "neg_bad_image.pgm", "reason": "truncated PGM"})

    # 3. Phase 2 fixtures: curved ridges (whorl & arch), degraded quality,
    #    static 3-axis gravity calibration, clipped/dropout vibration, manifests.
    w_c, h_c = 320, 320
    yc, xc = np.mgrid[0:h_c, 0:w_c].astype(np.float64)
    f0_curved = 0.115

    # Concentric whorl: phase = 2*pi*f0*r
    # Note: copy/recompute radius so Python 3.14 + NumPy 2.2 temp elision cannot
    # mutate a shared radius array in place across expressions.
    dx_sp = xc - 160.0
    dy_sp = yc - 160.0
    whorl_phase = 2.0 * math.pi * f0_curved * np.hypot(dx_sp, dy_sp)
    whorl = np.clip(np.rint(128.0 + 80.0 * np.cos(whorl_phase)), 0, 255).astype(np.uint8)
    write_png(out_dir / "fp_curved_whorl_500ppi.png", whorl, ppi=500.0)

    # Single-arm Archimedean spiral whorl: phase = 2*pi*f0*r + m*atan2(dy, dx)
    spiral_arms = 1
    spiral_phase = 2.0 * math.pi * f0_curved * np.hypot(dx_sp, dy_sp) + float(spiral_arms) * np.arctan2(dy_sp, dx_sp)
    spiral = np.clip(np.rint(128.0 + 80.0 * np.cos(spiral_phase)), 0, 255).astype(np.uint8)
    write_png(out_dir / "fp_archimedean_spiral_500ppi.png", spiral, ppi=500.0)

    # Smooth Gaussian arch: phase = 2*pi*f0*(y - A*exp(-((x-160)^2)/(2*sigma^2)))
    arch_amp = 45.0
    arch_sigma = 80.0
    arch_curve = arch_amp * np.exp(-((xc - 160.0) ** 2) / (2.0 * arch_sigma ** 2))
    arch = np.clip(np.rint(128.0 + 80.0 * np.cos(2.0 * math.pi * f0_curved * (yc - arch_curve))), 0, 255).astype(np.uint8)
    write_png(out_dir / "fp_curved_arch_500ppi.png", arch, ppi=500.0)

    # Severely clipped fingerprint image.
    clipped_fp = make_grating(128, 128, 0.125, 30.0, contrast_amp=80.0)
    clipped_fp = np.where(clipped_fp >= 128, 255, 0).astype(np.uint8)
    write_png(out_dir / "fp_degraded_clipped.png", clipped_fp, ppi=500.0)

    # Static 3-axis accelerometer calibration recordings (tilted 1g ok vs +12% bad).
    t_cal = np.arange(300, dtype=np.float64) / 100.0
    g_std = 9.80665
    g_vec = np.array([0.3, 0.4, math.sqrt(1.0 - 0.09 - 0.16)]) * g_std
    cal_ok = g_vec[None, :] + rng.normal(0.0, 0.02, size=(300, 3))
    write_vibration_csv(
        out_dir / "vib_static_cal_ok.csv",
        t_cal,
        [("ax_m_s2", cal_ok[:, 0]), ("ay_m_s2", cal_ok[:, 1]), ("az_m_s2", cal_ok[:, 2])],
    )
    cal_bad = 1.12 * g_vec[None, :] + rng.normal(0.0, 0.02, size=(300, 3))
    write_vibration_csv(
        out_dir / "vib_static_cal_bad.csv",
        t_cal,
        [("ax_m_s2", cal_bad[:, 0]), ("ay_m_s2", cal_bad[:, 1]), ("az_m_s2", cal_bad[:, 2])],
    )

    # Clipped + dropout vibration recording.
    sig_deg = 2.0 * np.sin(2.0 * math.pi * 25.0 * t)
    sig_deg[:300] = 10.0
    sig_deg[1000:1400] = 0.0
    write_vibration_csv(out_dir / "vib_clipped_dropout.csv", t, [("ax_m_s2", sig_deg)])

    # Sidecar manifests (valid FP, valid VIB, invalid PII/Nyquist).
    (out_dir / "manifest_fp_sample.json").write_text(json.dumps({
        "modality": "fingerprint",
        "subject_id": "SYNTH-0001",
        "session_id": "SES-01",
        "protocol_id": "HBME-P2-SYNTH",
        "consent_ref": "SYNTHETIC-FIXTURE",
        "acquired_utc": "2026-12-20T17:00:00Z",
        "device_model": "Synthetic-Grating-Generator",
        "device_id_token": "GEN-01",
        "calibration_ref": "EXACT-PPI",
        "ppi_x": 500.0,
        "ppi_y": 500.0
    }, indent=2) + "\n", encoding="utf-8")

    (out_dir / "manifest_vib_sample.json").write_text(json.dumps({
        "modality": "vibration",
        "subject_id": "SYNTH-0001",
        "session_id": "SES-01",
        "protocol_id": "HBME-P2-SYNTH",
        "consent_ref": "SYNTHETIC-FIXTURE",
        "acquired_utc": "2026-12-20T17:05:00Z",
        "device_model": "Synthetic-Accel-Generator",
        "device_id_token": "ACC-01",
        "calibration_ref": "SYNTH-CAL-01",
        "calibration_date": "2026-12-01",
        "calibration_scale": 1.0,
        "calibration_offset": 0.0,
        "body_site_code": "BENCH",
        "mounting_method": "stud_mount_iso5348",
        "orientation_note": "+z vertical",
        "sample_rate_hz": 1000.0,
        "sensor_bandwidth_hz": 450.0,
        "antialias_cutoff_hz": 400.0
    }, indent=2) + "\n", encoding="utf-8")

    (out_dir / "manifest_bad_nyquist.json").write_text(json.dumps({
        "modality": "vibration",
        "subject_id": "SYNTH-0001",
        "acquired_utc": "2026-12-20T17:05:00Z",
        "calibration_ref": "SYNTH-CAL-01",
        "mounting_method": "stud_mount_iso5348",
        "sample_rate_hz": 1000.0,
        "antialias_cutoff_hz": 650.0
    }, indent=2) + "\n", encoding="utf-8")

    metadata["phase2"] = {
        "whorl_file": "fp_curved_whorl_500ppi.png",
        "spiral_file": "fp_archimedean_spiral_500ppi.png",
        "spiral_arms": spiral_arms,
        "arch_file": "fp_curved_arch_500ppi.png",
        "curved_f0": f0_curved,
        "arch_amp": arch_amp,
        "arch_sigma": arch_sigma,
        "clipped_fp_file": "fp_degraded_clipped.png",
        "static_cal_ok_file": "vib_static_cal_ok.csv",
        "static_cal_bad_file": "vib_static_cal_bad.csv",
        "clipped_vib_file": "vib_clipped_dropout.csv",
        "manifest_fp": "manifest_fp_sample.json",
        "manifest_vib": "manifest_vib_sample.json",
        "manifest_bad_nyquist": "manifest_bad_nyquist.json",
    }

    metadata["fingerprints"] = fp_list
    metadata["vibrations"] = vib_list
    metadata["negative_cases"] = neg_list
    (out_dir / "fixtures_manifest.json").write_text(
        json.dumps(metadata, indent=2) + "\n", encoding="utf-8"
    )
    print(f"Generated synthetic fixtures in {out_dir}")


if __name__ == "__main__":
    main()
