#!/usr/bin/env python3
"""Virtual sliding-finger tactile transducer simulator for HBME.

Samples a grayscale fingerprint image with *explicitly known* physical scale
(PPI X/Y) along a straight scan chord at constant sliding velocity v (mm/s),
converts spatial intensity variation into a zero-mean simulated normal
acceleration signal (a = -d^2z/dt^2, RMS-normalized to m/s^2), and writes a
uniformly sampled CSV suitable for `hbme vibration analyze`.

Scientific scope note:
The output CSV is a *simulated* tactile waveform derived from an image and an
assumed velocity v. It is NOT a real accelerometer recording and does not imply
that fingerprint spatial frequency (cycles/mm) equals any intrinsic body
frequency (Hz).
"""

from __future__ import annotations

import argparse
import json
import math
from pathlib import Path

import numpy as np
from PIL import Image, ImageOps


def _intersect_line_with_rect(
    p0_x: float,
    p0_y: float,
    ux: float,
    uy: float,
    xmin: float,
    ymin: float,
    xmax: float,
    ymax: float,
) -> tuple[float, float]:
    """Return parameter range (t_min, t_max) where p0 + t*u lies inside rect."""
    t_min = -math.inf
    t_max = math.inf
    if abs(ux) < 1e-12:
        if p0_x < xmin or p0_x > xmax:
            raise ValueError("Scan line misses the image rectangle horizontally.")
    else:
        tx1 = (xmin - p0_x) / ux
        tx2 = (xmax - p0_x) / ux
        t_min = max(t_min, min(tx1, tx2))
        t_max = min(t_max, max(tx1, tx2))

    if abs(uy) < 1e-12:
        if p0_y < ymin or p0_y > ymax:
            raise ValueError("Scan line misses the image rectangle vertically.")
    else:
        ty1 = (ymin - p0_y) / uy
        ty2 = (ymax - p0_y) / uy
        t_min = max(t_min, min(ty1, ty2))
        t_max = min(t_max, max(ty1, ty2))

    if not math.isfinite(t_min) or not math.isfinite(t_max) or t_max <= t_min:
        raise ValueError("Scan line does not intersect the image interior.")
    return t_min, t_max


def _bilinear_sample(img: np.ndarray, xs: np.ndarray, ys: np.ndarray) -> np.ndarray:
    """Vectorized bilinear interpolation at continuous pixel coordinates."""
    h, w = img.shape
    x_clamped = np.clip(xs, 0.0, float(w - 1))
    y_clamped = np.clip(ys, 0.0, float(h - 1))
    x0 = np.floor(x_clamped).astype(np.int64)
    y0 = np.floor(y_clamped).astype(np.int64)
    x1 = np.minimum(x0 + 1, w - 1)
    y1 = np.minimum(y0 + 1, h - 1)
    wx = x_clamped - x0
    wy = y_clamped - y0
    top = img[y0, x0] * (1.0 - wx) + img[y0, x1] * wx
    bot = img[y1, x0] * (1.0 - wx) + img[y1, x1] * wx
    return top * (1.0 - wy) + bot * wy


def _gaussian_smooth_1d(arr: np.ndarray, sigma_samples: float) -> np.ndarray:
    """Pure-NumPy 1D Gaussian low-pass smoothing with edge-value padding."""
    if sigma_samples < 0.35 or arr.size < 4:
        return arr
    radius = max(1, min(arr.size - 1, int(math.ceil(3.5 * sigma_samples))))
    k = np.arange(-radius, radius + 1, dtype=np.float64)
    kernel = np.exp(-0.5 * (k / sigma_samples) ** 2)
    kernel /= float(np.sum(kernel))
    padded = np.pad(arr, pad_width=radius, mode="edge")
    return np.convolve(padded, kernel, mode="valid")


def _tukey_window(n: int, alpha: float = 0.16) -> np.ndarray:
    """Raised-cosine Tukey taper (alpha=0.16 => 8% taper on each end)."""
    if n <= 1 or alpha <= 0.0:
        return np.ones(n, dtype=np.float64)
    if alpha >= 1.0:
        return np.hanning(n)
    w = np.ones(n, dtype=np.float64)
    edge = max(1, int(round(0.5 * alpha * (n - 1))))
    if 2 * edge >= n:
        return np.hanning(n)
    idx = np.arange(edge, dtype=np.float64)
    taper = 0.5 * (1.0 - np.cos(math.pi * idx / float(edge)))
    w[:edge] = taper
    w[-edge:] = taper[::-1]
    return w


def simulate_tactile_slide(
    image_path: Path,
    out_csv: Path,
    ppi_x: float,
    ppi_y: float,
    velocity_mm_s: float = 60.0,
    angle_deg: float = 0.0,
    offset_frac: float = 0.0,
    sample_rate_hz: float = 2000.0,
    min_duration_s: float = 1.6,
    roi: tuple[int, int, int, int] | None = None,
    target_rms_m_s2: float = 1.0,
    line_endpoints_px: tuple[tuple[float, float], tuple[float, float]] | None = None,
) -> dict[str, object]:
    """Simulate sliding a fingertip across a calibrated ridge image.

    Returns a metadata dict describing the chord geometry, sampling rate,
    recommended Welch segment length, and explicit simulation disclaimer.
    """
    if not (math.isfinite(ppi_x) and ppi_x > 0.0 and math.isfinite(ppi_y) and ppi_y > 0.0):
        raise ValueError("ppi_x and ppi_y must be finite positive numbers (physical scale required).")
    if not (math.isfinite(velocity_mm_s) and 5.0 <= velocity_mm_s <= 500.0):
        raise ValueError("velocity_mm_s must be finite and within [5.0, 500.0] mm/s.")
    if not math.isfinite(angle_deg):
        raise ValueError("angle_deg must be finite.")
    if not (math.isfinite(offset_frac) and -0.8 <= offset_frac <= 0.8):
        raise ValueError("offset_frac must be finite and within [-0.8, 0.8].")
    if not (math.isfinite(sample_rate_hz) and 200.0 <= sample_rate_hz <= 20000.0):
        raise ValueError("sample_rate_hz must be finite and within [200.0, 20000.0] Hz.")
    if not (math.isfinite(target_rms_m_s2) and target_rms_m_s2 > 0.0):
        raise ValueError("target_rms_m_s2 must be finite and positive.")

    with Image.open(image_path) as im:
        gray = ImageOps.exif_transpose(im).convert("L")
        arr = np.asarray(gray, dtype=np.float64)

    ox, oy = 0, 0
    if line_endpoints_px is None and roi is not None:
        x0, y0, x1, y1 = roi
        h_full, w_full = arr.shape
        x0 = max(0, min(w_full, int(x0)))
        x1 = max(0, min(w_full, int(x1)))
        y0 = max(0, min(h_full, int(y0)))
        y1 = max(0, min(h_full, int(y1)))
        if (x1 - x0) < 16 or (y1 - y0) < 16:
            raise ValueError("ROI is too small for tactile slide simulation.")
        arr = arr[y0:y1, x0:x1]
        ox, oy = x0, y0

    h, w = arr.shape
    if w < 16 or h < 16:
        raise ValueError("Image must be at least 16x16 pixels.")

    if line_endpoints_px is not None:
        (raw_x0, raw_y0), (raw_x1, raw_y1) = line_endpoints_px
        if not (
            math.isfinite(raw_x0)
            and math.isfinite(raw_y0)
            and math.isfinite(raw_x1)
            and math.isfinite(raw_y1)
        ):
            raise ValueError("Scan line endpoints must be finite pixel coordinates.")
        sx0 = max(0.0, min(float(w - 1), float(raw_x0)))
        sy0 = max(0.0, min(float(h - 1), float(raw_y0)))
        sx1 = max(0.0, min(float(w - 1), float(raw_x1)))
        sy1 = max(0.0, min(float(h - 1), float(raw_y1)))
        angle_deg = math.degrees(math.atan2(sy1 - sy0, sx1 - sx0)) % 360.0
    else:
        # Scan direction clockwise from +x in image coords (+y down).
        rad = math.radians(angle_deg)
        ux, uy = math.cos(rad), math.sin(rad)
        nx, ny = -math.sin(rad), math.cos(rad)
        cx, cy = 0.5 * (w - 1), 0.5 * (h - 1)
        half_perp = max(0.0, 0.5 * (w * abs(math.sin(rad)) + h * abs(math.cos(rad))) - 4.0)
        p0_x = cx + offset_frac * half_perp * nx
        p0_y = cy + offset_frac * half_perp * ny

        xmin, ymin = 2.0, 2.0
        xmax, ymax = float(w - 3), float(h - 3)
        t_min, t_max = _intersect_line_with_rect(p0_x, p0_y, ux, uy, xmin, ymin, xmax, ymax)
        sx0 = p0_x + t_min * ux
        sy0 = p0_y + t_min * uy
        sx1 = p0_x + t_max * ux
        sy1 = p0_y + t_max * uy

    chord_px = math.hypot(sx1 - sx0, sy1 - sy0)
    if chord_px < 16.0:
        raise ValueError(f"Scan chord too short ({chord_px:.1f} px < 16 px); adjust offset or angle.")

    dx_mm = ((sx1 - sx0) / ppi_x) * 25.4
    dy_mm = ((sy1 - sy0) / ppi_y) * 25.4
    chord_length_mm = math.hypot(dx_mm, dy_mm)
    pass_duration_s = chord_length_mm / velocity_mm_s
    pass_samples = int(round(pass_duration_s * sample_rate_hz))
    if pass_samples < 32:
        raise ValueError(
            f"Pass too short ({pass_samples} samples at {sample_rate_hz:.0f} Hz); "
            "decrease velocity, increase sample rate, or widen ROI."
        )

    frac = np.linspace(0.0, 1.0, pass_samples, endpoint=False, dtype=np.float64)
    xs = sx0 + frac * (sx1 - sx0)
    ys = sy0 + frac * (sy1 - sy0)
    z = _bilinear_sample(arr, xs, ys)
    z = z - np.mean(z)

    # Physical fingertip-contact low-pass smoothing (sigma = 0.05 mm) so the
    # 2nd derivative does not amplify JPEG/paper grain on real photographs.
    sigma_samp = min(
        max(0.6, (0.05 / velocity_mm_s) * sample_rate_hz),
        max(1.0, float(pass_samples) / 12.0),
    )
    z_sm = _gaussian_smooth_1d(z, sigma_samp)

    # Simulated normal tactile acceleration: a = -d^2z/dt^2 (central difference).
    acc = np.empty_like(z_sm)
    acc[1:-1] = -(z_sm[2:] - 2.0 * z_sm[1:-1] + z_sm[:-2])
    acc[0] = acc[1]
    acc[-1] = acc[-2]
    acc = acc * _tukey_window(pass_samples, alpha=0.16)
    acc = acc - np.mean(acc)

    rms = float(np.sqrt(np.mean(acc * acc)))
    if not math.isfinite(rms) or rms < 1e-12:
        raise ValueError("Selected scan line has negligible ridge contrast (blank or flat region).")
    acc = acc * (target_rms_m_s2 / rms)

    # Largest power of 2 <= pass_samples, clamped to [64, 1024] (32 if pass_samples < 64).
    if pass_samples < 64:
        rec_seg = 32
    else:
        rec_seg = 64
        while rec_seg * 2 <= pass_samples and rec_seg * 2 <= 1024:
            rec_seg *= 2

    target_frames = max(2 * rec_seg, int(round(min_duration_s * sample_rate_hz)))
    chunks: list[np.ndarray] = []
    total = 0
    forward = True
    while total < target_frames:
        chunks.append(acc if forward else acc[::-1])
        total += pass_samples
        forward = not forward
    sig = np.concatenate(chunks)
    t = np.arange(sig.shape[0], dtype=np.float64) / sample_rate_hz

    out_csv.parent.mkdir(parents=True, exist_ok=True)
    with out_csv.open("w", encoding="utf-8") as f:
        f.write("time_s,ax_m_s2\n")
        for i in range(sig.shape[0]):
            f.write(f"{t[i]:.10f},{sig[i]:.10g}\n")

    return {
        "csv_path": str(out_csv),
        "sample_rate_hz": float(sample_rate_hz),
        "frame_count": int(sig.shape[0]),
        "pass_samples": int(pass_samples),
        "pass_duration_s": float(pass_duration_s),
        "chord_length_mm": float(chord_length_mm),
        "recommended_segment_length": int(rec_seg),
        "velocity_mm_s": float(velocity_mm_s),
        "angle_deg": float(angle_deg),
        "offset_frac": float(offset_frac),
        "ppi_x": float(ppi_x),
        "ppi_y": float(ppi_y),
        "line_start_px": (float(ox + sx0), float(oy + sy0)),
        "line_end_px": (float(ox + sx1), float(oy + sy1)),
        "simulated": True,
        "disclaimer": (
            "Simulated tactile transducer signal derived from a calibrated image "
            "and assumed sliding velocity; NOT a physical accelerometer measurement."
        ),
    }


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Simulate sliding a fingertip across a calibrated fingerprint image."
    )
    parser.add_argument("--image", type=Path, required=True)
    parser.add_argument("--ppi-x", type=float, required=True)
    parser.add_argument("--ppi-y", type=float, required=True)
    parser.add_argument("--velocity", type=float, default=60.0, help="Scan velocity in mm/s")
    parser.add_argument("--angle", type=float, default=0.0, help="Scan angle in deg (0 = horizontal)")
    parser.add_argument("--offset", type=float, default=0.0, help="Perpendicular offset in [-0.8, 0.8]")
    parser.add_argument("--sample-rate", type=float, default=2000.0, help="Sample rate in Hz")
    parser.add_argument("--min-duration", type=float, default=1.6, help="Minimum output duration in s")
    parser.add_argument("--out-csv", type=Path, required=True)
    args = parser.parse_args()

    meta = simulate_tactile_slide(
        image_path=args.image,
        out_csv=args.out_csv,
        ppi_x=args.ppi_x,
        ppi_y=args.ppi_y,
        velocity_mm_s=args.velocity,
        angle_deg=args.angle,
        offset_frac=args.offset,
        sample_rate_hz=args.sample_rate,
        min_duration_s=args.min_duration,
    )
    print(json.dumps(meta, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
