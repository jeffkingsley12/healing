#!/usr/bin/env python3
"""HBME Workstation — desktop graphical front-end for the HBME engine.

The GUI is a thin layer over the `hbme` CLI. All analysis, quality scoring and
synthesis run inside the validated C11 engine; this file only collects
parameters, launches the CLI, and visualises the JSON/WAV outputs. No GUI
dependency enters the scientific engine.

Requirements: Python 3, Tkinter, NumPy, Matplotlib, Pillow.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import wave
from pathlib import Path
from typing import Callable

def _ensure_gui_python() -> None:
    """Re-exec with a Python interpreter that has numpy, matplotlib, PIL, and tkinter."""
    try:
        import matplotlib  # noqa: F401
        import numpy  # noqa: F401
        import PIL  # noqa: F401
        import tkinter  # noqa: F401
        return
    except ImportError as missing_exc:
        if os.environ.get("HBME_GUI_REEXEC") == "1":
            print(
                f"HBME Workstation requires numpy, matplotlib, pillow, and tkinter ({missing_exc}).\n"
                "Install them with: pip install numpy matplotlib pillow",
                file=sys.stderr,
            )
            raise SystemExit(2)

    # Compare path (not realpath): a venv python symlink shares realpath with
    # /usr/local/bin/python3 but isolates site-packages via its own pyvenv.cfg.
    cur = os.path.abspath(sys.executable)
    candidates: list[str] = []
    for cand in (
        "/usr/local/bin/python3",
        "/usr/bin/python3",
        shutil.which("python3.14"),
        shutil.which("python3.13"),
    ):
        if cand and os.path.isfile(cand) and os.access(cand, os.X_OK):
            if os.path.abspath(cand) != cur and cand not in candidates:
                candidates.append(cand)

    env = dict(os.environ)
    env["HBME_GUI_REEXEC"] = "1"
    env.pop("PYTHONHOME", None)
    env.pop("PYTHONPATH", None)
    env.pop("VIRTUAL_ENV", None)

    for cand in candidates:
        probe = subprocess.run(
            [cand, "-c", "import numpy, matplotlib, PIL, tkinter"],
            env=env,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )
        if probe.returncode == 0:
            os.execve(cand, [cand, *sys.argv], env)

    print(
        "HBME Workstation could not find a Python interpreter with numpy, matplotlib, pillow, and tkinter.\n"
        "Try running with: /usr/local/bin/python3 apps/hbme-gui/hbme_gui.py\n"
        "or install dependencies: pip install numpy matplotlib pillow",
        file=sys.stderr,
    )
    raise SystemExit(2)


_ensure_gui_python()

import numpy as np  # noqa: E402
import tkinter as tk  # noqa: E402
from tkinter import filedialog, messagebox, ttk  # noqa: E402

import matplotlib

matplotlib.use("TkAgg")
from matplotlib.backends.backend_tkagg import FigureCanvasTkAgg  # noqa: E402
from matplotlib.figure import Figure  # noqa: E402
from matplotlib.patches import Rectangle  # noqa: E402
from matplotlib.widgets import RectangleSelector  # noqa: E402
from PIL import Image, ImageOps  # noqa: E402

from phone_mic import PhoneMicServer, setup_adb_phone_mic  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[2]
FIXTURES = REPO_ROOT / "tests" / "fixtures" / "generated"
TOOLS_PYTHON = str(REPO_ROOT / "tools" / "python")
if TOOLS_PYTHON not in sys.path:
    sys.path.insert(0, TOOLS_PYTHON)

from tactile_sim import simulate_tactile_slide  # noqa: E402
from ppg_hrv import (  # noqa: E402
    PPG_DISCLAIMER,
    analyze_ppg_samples,
    analyze_rr_intervals_csv,
    select_best_resonance_trial,
)

PRESETS = ["sine", "smooth-pulse", "warm-bowl", "breath-pad", "pink-rain", "binaural", "tanpura-drone"]
AMBIENT = {"warm-bowl", "breath-pad", "pink-rain", "binaural", "tanpura-drone"}

SCOPE_NOTE = (
    "Research measurement tool. Fingerprint spatial frequency (cycles/mm) and "
    "vibration temporal frequency (Hz) are different physical quantities. "
    "Generated sounds are experimental relaxation stimuli, not medical treatment."
)


def find_hbme(explicit: str | None) -> Path:
    candidates = []
    if explicit:
        candidates.append(Path(explicit))
    if os.environ.get("HBME_BIN"):
        candidates.append(Path(os.environ["HBME_BIN"]))
    candidates += [
        REPO_ROOT / "build" / "release" / "hbme",
        REPO_ROOT / "build" / "debug" / "hbme",
        REPO_ROOT / "build" / "asan-ubsan" / "hbme",
    ]
    which = shutil.which("hbme")
    if which:
        candidates.append(Path(which))
    for c in candidates:
        if c.is_file() and os.access(c, os.X_OK):
            return c
    raise FileNotFoundError(
        "Could not find the 'hbme' executable. Build it first:\n"
        "  cmake --preset release && cmake --build --preset release\n"
        "or pass --hbme /path/to/hbme"
    )


def find_player() -> list[str] | None:
    for cmd in (["pw-play"], ["paplay"], ["aplay", "-q"], ["ffplay", "-nodisp", "-autoexit", "-loglevel", "error"]):
        if shutil.which(cmd[0]):
            return cmd
    return None


def find_raw_stream_cmd(fs: int, channels: int) -> list[str] | None:
    if shutil.which("pw-play"):
        return ["pw-play", "--raw", "--rate", str(fs), "--channels", str(channels), "--format", "s16", "-"]
    if shutil.which("paplay"):
        return ["paplay", "--raw", f"--rate={fs}", f"--channels={channels}", "--format=s16le"]
    if shutil.which("aplay"):
        return ["aplay", "-q", "-t", "raw", "-f", "S16_LE", "-r", str(fs), "-c", str(channels), "-"]
    return None


def find_recorder(out_wav: Path, duration_s: int = 3) -> tuple[list[str], bool] | None:
    """Return (cmd, needs_timed_stop) for a local mic recorder."""
    if shutil.which("pw-record"):
        return (["pw-record", "--rate", "16000", "--channels", "1", "--format", "s16", str(out_wav)], True)
    if shutil.which("arecord"):
        return (["arecord", "-q", "-d", str(duration_s), "-f", "S16_LE", "-r", "16000", "-c", "1", str(out_wav)], False)
    return None


def find_raw_mic_cmd(fs: int = 16000) -> list[str] | None:
    """Return command streaming mono 16-bit signed LE PCM from the local microphone."""
    if shutil.which("pw-record"):
        return ["pw-record", "--raw", "--rate", str(fs), "--channels", "1", "--format", "s16", "-"]
    if shutil.which("arecord"):
        return ["arecord", "-q", "-t", "raw", "-f", "S16_LE", "-r", str(fs), "-c", "1", "-"]
    return None


def compute_stft_db(
    samples: np.ndarray,
    fs: float,
    nperseg: int = 256,
    noverlap: int | None = None,
) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Compute a normalized Hann-windowed STFT power spectrogram in dB.

    Returns (times_s, freqs_hz, spec_db) where spec_db has shape
    (n_freqs, n_times), peak-normalized to 0 dB with a -80 dB floor.
    """
    sig = np.asarray(samples, dtype=np.float64)
    if sig.ndim > 1:
        sig = sig[:, 0]
    if not np.isfinite(fs) or fs <= 0.0:
        raise ValueError("Sample rate fs must be finite and positive.")
    if sig.size < 32:
        raise ValueError("Signal too short for STFT spectrogram (need at least 32 samples).")
    sig = sig - np.mean(sig)

    win = int(min(max(32, nperseg), sig.size))
    # Prefer largest power of 2 <= win for fast rfft.
    p2 = 1 << int(np.floor(np.log2(win)))
    if p2 >= 32:
        win = p2
    if noverlap is None:
        ov = (3 * win) // 4
    else:
        ov = max(0, min(win - 1, int(noverlap)))
    step = max(1, win - ov)
    if sig.size < win:
        raise ValueError("Signal shorter than STFT window.")

    starts = np.arange(0, sig.size - win + 1, step, dtype=np.int64)
    window = np.hanning(win)
    w_norm = float(np.sum(window)) or 1.0
    frames = np.stack([sig[s : s + win] * window for s in starts], axis=0)
    power = (np.abs(np.fft.rfft(frames, axis=1)) / w_norm) ** 2
    peak = float(np.max(power))
    if peak <= 1e-24:
        spec_db = np.full((power.shape[1], power.shape[0]), -80.0, dtype=np.float64)
    else:
        spec_db = 10.0 * np.log10(np.maximum(power.T / peak, 1e-8))
    freqs_hz = np.fft.rfftfreq(win, d=1.0 / fs)
    times_s = (starts.astype(np.float64) + 0.5 * float(win)) / fs
    return times_s, freqs_hz, spec_db


def _box_blur_2d(arr: np.ndarray, radius: int) -> np.ndarray:
    """Fast pure-NumPy separable box filter using cumulative sums."""
    if radius <= 0:
        return arr.copy()
    k = 2 * radius + 1
    p = np.pad(arr, ((radius, radius), (radius, radius)), mode="edge")
    cs_y = np.cumsum(np.pad(p, ((1, 0), (0, 0)), mode="constant"), axis=0)
    b_y = (cs_y[k:, :] - cs_y[:-k, :]) / float(k)
    cs_x = np.cumsum(np.pad(b_y, ((0, 0), (1, 0)), mode="constant"), axis=1)
    return (cs_x[:, k:] - cs_x[:, :-k]) / float(k)


def auto_detect_fp_params(img_path: Path) -> dict[str, object]:
    """Automatically detect foreground ROI, ridge frequency band, and patch size.

    Pure NumPy + Pillow (no SciPy dependency). Never invents physical PPI; all
    outputs are strictly in pixel / cycles-per-pixel coordinates.
    """
    with Image.open(img_path) as im:
        a = np.asarray(ImageOps.exif_transpose(im).convert("L"), dtype=np.float64)
    h, w = a.shape
    roi: tuple[int, int, int, int] | None = None

    # Downsample to <= 320 px on long side for fast ROI texture segmentation.
    scale = max(1, int(max(h, w) // 320))
    ds = a[::scale, ::scale]
    dh, dw = ds.shape
    if min(dh, dw) >= 48:
        r_hp = max(2, min(dh, dw) // 25)
        r_en = max(3, min(dh, dw) // 22)
        hp = ds - _box_blur_2d(ds, r_hp)
        energy = _box_blur_2d(hp * hp, r_en)

        # Compare thin border band against interior: only crop if border is genuinely low-texture.
        by = max(2, int(0.05 * dh))
        bx = max(2, int(0.05 * dw))
        border_mask = np.zeros_like(energy, dtype=bool)
        border_mask[:by, :] = True
        border_mask[-by:, :] = True
        border_mask[:, :bx] = True
        border_mask[:, -bx:] = True
        interior = energy[~border_mask]
        border_vals = energy[border_mask]
        int_p75 = float(np.percentile(interior, 75)) if interior.size else 0.0
        brd_med = float(np.median(border_vals)) if border_vals.size else 0.0

        if int_p75 > 1e-6 and brd_med < 0.35 * int_p75:
            # Suppress outer 3% margin lines (e.g., paper edges / ruled margins).
            my = max(1, int(0.03 * dh))
            mx = max(1, int(0.03 * dw))
            work_e = energy.copy()
            work_e[:my, :] = 0.0
            work_e[-my:, :] = 0.0
            work_e[:, :mx] = 0.0
            work_e[:, -mx:] = 0.0
            thr = max(float(np.percentile(work_e, 45)), 0.22 * float(np.max(work_e)))
            ys, xs = np.where(work_e >= thr)
            if xs.size > 80 and (int(xs.max()) - int(xs.min())) > 0.25 * dw:
                x0 = max(0, int(np.percentile(xs, 3) * scale))
                x1 = min(w, int(np.percentile(xs, 97) * scale))
                y0 = max(0, int(np.percentile(ys, 3) * scale))
                y1 = min(h, int(np.percentile(ys, 97) * scale))
                if (x1 - x0) >= 128 and (y1 - y0) >= 128 and (x1 - x0) * (y1 - y0) < 0.88 * w * h:
                    roi = (x0, y0, x1, y1)

    sub = a[roi[1] : roi[3], roi[0] : roi[2]] if roi is not None else a
    sh, sw = sub.shape
    min_dim = min(sh, sw)
    win = 256 if min_dim >= 256 else (128 if min_dim >= 128 else 64)
    if min_dim < 64:
        return {
            "roi": roi,
            "f_est": 0.1,
            "period_px": 10.0,
            "patch_size": 32,
            "patch_step": 16,
            "min_freq": 0.0,
            "max_freq": 0.0,
            "print_width_px": (roi[2] - roi[0]) if roi is not None else w,
        }

    # Accumulate radial 2D FFT power across up to a 4x4 grid of patches.
    hw = np.outer(np.hanning(win), np.hanning(win))
    c = win // 2
    yy, xx = np.mgrid[-c:c, -c:c]
    rr = np.hypot(yy, xx).astype(np.int64)
    rad_acc = np.zeros(c + 1, dtype=np.float64)
    counts = np.maximum(np.bincount(rr.ravel(), minlength=c + 1)[: c + 1], 1)

    if sh <= win:
        ys_grid = [0]
    else:
        ys_grid = sorted({int(round(v)) for v in np.linspace(0, sh - win, min(4, max(1, sh // (win // 2))))})
    if sw <= win:
        xs_grid = [0]
    else:
        xs_grid = sorted({int(round(v)) for v in np.linspace(0, sw - win, min(4, max(1, sw // (win // 2))))})

    r_hp_sub = max(8, win // 8)
    for y in ys_grid:
        for x in xs_grid:
            p = sub[y : y + win, x : x + win]
            # Fast local background removal via downsampled box blur.
            p_hp = p - _box_blur_2d(p, r_hp_sub)
            p_hp = p_hp - np.mean(p_hp)
            F = np.abs(np.fft.fftshift(np.fft.fft2(p_hp * hw))) ** 2
            rad = np.bincount(rr.ravel(), F.ravel(), minlength=c + 1)[: c + 1] / counts
            rad_acc += rad

    r_lo = max(3, int(np.ceil(0.012 * win)))
    r_hi = min(c - 1, int(np.floor(0.32 * win)))
    k_peak = r_lo + int(np.argmax(rad_acc[r_lo : r_hi + 1]))
    f_est = float(k_peak) / float(win)
    period_px = 1.0 / max(f_est, 1e-6)

    target = 4.0 * period_px
    patch_size = 64
    best_dist = float("inf")
    for cand in (64, 128, 256):
        if cand <= min_dim:
            dist = abs(float(cand) - target)
            if dist < best_dist:
                best_dist = dist
                patch_size = cand
    if target > 90.0 and min_dim >= 128:
        patch_size = max(patch_size, 128)
    patch_step = max(16, patch_size // 2)
    min_freq = round(max(2.0 / float(patch_size), 0.55 * f_est), 4)
    max_freq = round(min(0.45, 2.2 * f_est), 4)
    if min_freq >= max_freq:
        min_freq, max_freq = 0.0, 0.0

    return {
        "roi": roi,
        "f_est": f_est,
        "period_px": period_px,
        "patch_size": patch_size,
        "patch_step": patch_step,
        "min_freq": min_freq,
        "max_freq": max_freq,
        "print_width_px": (roi[2] - roi[0]) if roi is not None else w,
    }


def auto_pick_scan_line(
    fp_report: dict,
    report_roi: tuple[int, int, int, int] | None,
    img_size: tuple[int, int],
) -> tuple[tuple[float, float], tuple[float, float]]:
    """Choose a clean perpendicular tactile scan chord across the analyzed ROI."""
    w_full, h_full = img_size
    if report_roi is not None:
        rx0, ry0, rx1, ry1 = report_roi
    else:
        rx0, ry0, rx1, ry1 = 0, 0, w_full, h_full
    rw = float(rx1 - rx0)
    rh = float(ry1 - ry0)
    inset = min(8.0, 0.1 * min(rw, rh))
    xmin, xmax = float(rx0) + inset, float(rx1) - inset
    ymin, ymax = float(ry0) + inset, float(ry1) - inset

    patches = [p for p in fp_report.get("patches", []) if p.get("valid")]
    inner = [
        p for p in patches
        if (rx0 + 0.15 * rw) <= (rx0 + p["x_px"] + 0.5 * p["width_px"]) <= (rx0 + 0.85 * rw)
        and (ry0 + 0.15 * rh) <= (ry0 + p["y_px"] + 0.5 * p["height_px"]) <= (ry0 + 0.85 * rh)
    ]
    pool = inner if inner else patches
    if not pool:
        cy = 0.5 * (ymin + ymax)
        return (xmin, cy), (xmax, cy)

    best = max(pool, key=lambda p: float(p.get("confidence", 0.0)))
    cx = float(rx0) + float(best["x_px"]) + 0.5 * float(best["width_px"])
    cy = float(ry0) + float(best["y_px"]) + 0.5 * float(best["height_px"])
    # Scan perpendicular to ridge tangent (ridge normal = orientation + 90 deg).
    scan_rad = np.radians(float(best["ridge_orientation_deg"]) + 90.0)
    ux = float(np.cos(scan_rad))
    uy = float(np.sin(scan_rad))

    t_min, t_max = -1e9, 1e9
    if abs(ux) > 1e-12:
        tx1, tx2 = (xmin - cx) / ux, (xmax - cx) / ux
        t_min = max(t_min, min(tx1, tx2))
        t_max = min(t_max, max(tx1, tx2))
    if abs(uy) > 1e-12:
        ty1, ty2 = (ymin - cy) / uy, (ymax - cy) / uy
        t_min = max(t_min, min(ty1, ty2))
        t_max = min(t_max, max(ty1, ty2))
    if t_max <= t_min:
        cy_mid = 0.5 * (ymin + ymax)
        return (xmin, cy_mid), (xmax, cy_mid)
    return (cx + t_min * ux, cy + t_min * uy), (cx + t_max * ux, cy + t_max * uy)


def estimate_voice_pitch_hz(samples: np.ndarray, fs: float, f_min: float = 75.0, f_max: float = 380.0) -> tuple[float, float]:
    """Estimate vocal fundamental frequency (Hz) via normalized autocorrelation.

    Returns (fundamental_hz, confidence_0_to_1).
    """
    sig = np.asarray(samples, dtype=np.float64)
    if sig.ndim > 1:
        sig = sig.mean(axis=1)
    if sig.size < int(fs * 0.2):
        raise RuntimeError("Recording too short to estimate vocal pitch.")
    sig = sig - np.mean(sig)
    rms = float(np.sqrt(np.mean(sig * sig)))
    if rms < 0.005:
        raise RuntimeError("Voice signal too quiet — hum closer to the microphone and try again.")

    # Use the loudest 0.5 s segment (or whole clip if shorter) for steady pitch.
    win_len = min(sig.size, int(round(0.5 * fs)))
    if sig.size > win_len:
        step = max(1, win_len // 4)
        best_start = 0
        best_e = -1.0
        for start in range(0, sig.size - win_len + 1, step):
            seg = sig[start : start + win_len]
            e = float(np.dot(seg, seg))
            if e > best_e:
                best_e = e
                best_start = start
        seg = sig[best_start : best_start + win_len]
    else:
        seg = sig

    seg = seg * np.hanning(seg.size)
    n_fft = 1 << int(np.ceil(np.log2(2 * seg.size)))
    spec = np.fft.rfft(seg, n=n_fft)
    ac = np.fft.irfft(spec * np.conj(spec), n=n_fft)[: seg.size]
    if ac[0] <= 1e-12:
        raise RuntimeError("Could not detect periodic voice signal.")
    ac_norm = ac / ac[0]

    lag_min = max(1, int(np.floor(fs / f_max)))
    lag_max = min(seg.size - 2, int(np.ceil(fs / f_min)))
    if lag_min >= lag_max:
        raise RuntimeError("Invalid autocorrelation lag bounds.")

    search = ac_norm[lag_min : lag_max + 1]
    peak_idx = int(np.argmax(search))
    lag = lag_min + peak_idx
    conf = float(search[peak_idx])
    if conf < 0.35:
        raise RuntimeError(f"Pitch confidence too low ({conf:.2f}) — try a steady hum ('mmm' or 'aah').")

    # Parabolic lag refinement.
    if lag_min < lag < lag_max:
        y_m, y_0, y_p = float(ac_norm[lag - 1]), float(ac_norm[lag]), float(ac_norm[lag + 1])
        denom = y_m - 2.0 * y_0 + y_p
        if abs(denom) > 1e-12:
            lag_ref = float(lag) + 0.5 * (y_m - y_p) / denom
        else:
            lag_ref = float(lag)
    else:
        lag_ref = float(lag)

    return float(fs / lag_ref), conf


def build_seamless_loop(
    data: np.ndarray,
    fs: float,
    fade_ms: float = 25.0,
    f0_hz: float | None = None,
) -> tuple[bytes, bytes]:
    """Build (intro_pcm, loop_pcm) for click-free, gapless streaming.

    Plays the original fade-in once as `intro_pcm`, then crossfades the tail
    of the steady-state interior into its head using an equal-power raised
    sine/cosine window (phase-aligned to an integer number of fundamental
    cycles when `f0_hz` is given).
    """
    n_frames, ch = data.shape
    trim = min(int(round(max(fade_ms, 0.0) * 1e-3 * fs)), n_frames // 6)
    intro = data[:trim]
    steady = data[trim : n_frames - trim]
    s_len = steady.shape[0]
    if s_len < 64:
        return (
            np.clip(np.rint(intro * 32767.0), -32768, 32767).astype("<i2").tobytes(),
            np.clip(np.rint(data * 32767.0), -32768, 32767).astype("<i2").tobytes(),
        )

    xfade = min(int(round(0.5 * fs)), s_len // 4)
    xfade = max(xfade, min(64, s_len // 4))
    loop_len = s_len - xfade
    if f0_hz is not None and f0_hz > 0.0 and fs > 0.0:
        cycles = max(1, int(round(loop_len * f0_hz / fs)))
        snapped = int(round(cycles * fs / f0_hz))
        if xfade <= snapped <= s_len - xfade:
            loop_len = snapped

    body = steady[:loop_len].copy()
    tail = steady[loop_len : loop_len + xfade]
    theta = 0.5 * np.pi * np.arange(xfade, dtype=np.float64) / float(xfade)
    # At k=0: sin(0)=0, cos(0)=1 => body[0] == steady[loop_len], exact neighbor of body[-1].
    body[:xfade] = body[:xfade] * np.sin(theta)[:, None] + tail * np.cos(theta)[:, None]

    intro_pcm = np.clip(np.rint(intro * 32767.0), -32768, 32767).astype("<i2").tobytes()
    loop_pcm = np.clip(np.rint(body * 32767.0), -32768, 32767).astype("<i2").tobytes()
    return intro_pcm, loop_pcm


def read_wav(path: Path) -> tuple[np.ndarray, float]:
    with wave.open(str(path), "rb") as wf:
        ch = wf.getnchannels()
        fs = float(wf.getframerate())
        raw = wf.readframes(wf.getnframes())
    data = np.frombuffer(raw, dtype="<i2").astype(np.float64) / 32767.0
    return data.reshape(-1, ch), fs


class HbmeWorkstation:
    def __init__(self, root: tk.Tk, hbme: Path, sync: bool = False) -> None:
        self.root = root
        self.hbme = hbme
        self.sync = sync  # Run jobs synchronously (used by --self-test).
        self.workdir = Path(tempfile.mkdtemp(prefix="hbme_gui_"))
        self.player_cmd = find_player()
        self.player_proc: subprocess.Popen | None = None
        self.looping = False
        self._stop_event = threading.Event()
        self._stream_thread: threading.Thread | None = None
        self.phone_server: PhoneMicServer | None = None

        self.fp_report: dict | None = None
        self.fp_report_path: Path | None = None
        self.fp_report_roi: tuple[int, int, int, int] | None = None
        self.fp_roi: tuple[int, int, int, int] | None = None
        self.fp_sim_line: tuple[tuple[float, float], tuple[float, float]] | None = None
        self.fp_img_size: tuple[int, int] | None = None
        self._fp_detected_width_px: int | None = None
        self.fp_selector: RectangleSelector | None = None
        self.fp_roi_patch: Rectangle | None = None
        self._fp_drag_start: tuple[float, float] | None = None
        self._fp_drag_artist = None
        self.vib_report: dict | None = None
        self.vib_report_path: Path | None = None
        self.vib_live_active = False
        self._vib_live_proc: subprocess.Popen | None = None
        self._vib_live_thread: threading.Thread | None = None
        self._vib_live_after_id: str | None = None
        self._vib_live_stop = threading.Event()
        self._vib_live_lock = threading.Lock()
        self._vib_live_fs = 16000.0
        self._vib_live_buf = np.zeros(16000 * 4, dtype=np.float64)
        self._vib_live_filled = 0
        self.synth_wav: Path | None = None
        self.synth_report: dict | None = None

        self._exp_snap_id = 0
        self.exp_rep_paths: list[Path] = []
        self.exp_x_paths: list[Path] = []
        self.exp_y_paths: list[Path] = []
        self.exp_rep_report: dict | None = None
        self.exp_rep_report_path: Path | None = None
        self.exp_cmp_report: dict | None = None
        self.exp_cmp_report_path: Path | None = None

        self.ppg_report: dict | None = None
        self.ppg_report_path: Path | None = None
        self.ppg_trials: list[dict] = []
        self._ppg_counter = 0
        self._pacer_active = False
        self._pacer_after_id: str | None = None
        self._pacer_t0 = 0.0

        root.title("HBME Workstation")
        root.geometry("1220x810")
        root.minsize(1000, 660)
        self._style()

        self.status = tk.StringVar(value=f"Engine: {hbme}")
        nb = ttk.Notebook(root)
        nb.pack(fill="both", expand=True, padx=8, pady=(8, 0))
        self.nb = nb

        self._build_fingerprint_tab(nb)
        self._build_vibration_tab(nb)
        self._build_sound_tab(nb)
        self._build_experiments_tab(nb)
        self._build_ppg_tab(nb)
        self._build_info_tab(nb)

        bar = ttk.Frame(root)
        bar.pack(fill="x", padx=8, pady=6)
        ttk.Label(bar, textvariable=self.status, style="Status.TLabel").pack(side="left")
        root.protocol("WM_DELETE_WINDOW", self.close)

    # ------------------------------------------------------------------ utils
    def _style(self) -> None:
        style = ttk.Style(self.root)
        if "clam" in style.theme_names():
            style.theme_use("clam")
        style.configure("Header.TLabel", font=("TkDefaultFont", 11, "bold"))
        style.configure("Status.TLabel", foreground="#555555")
        style.configure("Accent.TButton", font=("TkDefaultFont", 10, "bold"))

    def set_status(self, text: str) -> None:
        self.status.set(text)

    def run_job(self, label: str, work: Callable[[], object], done: Callable[[object], None]) -> None:
        """Run `work` off the UI thread, then call `done(result)` on the UI thread."""
        self.set_status(f"{label}…")

        def finish(result: object) -> None:
            if isinstance(result, Exception):
                self.set_status(f"{label} failed")
                if self.sync:
                    raise result
                messagebox.showerror("HBME", str(result))
            else:
                done(result)

        if self.sync:
            try:
                res = work()
            except Exception as exc:  # noqa: BLE001
                res = exc
            finish(res)
            return

        def worker() -> None:
            try:
                res = work()
            except Exception as exc:  # noqa: BLE001
                res = exc
            self.root.after(0, finish, res)

        threading.Thread(target=worker, daemon=True).start()

    def cli(self, args: list[str]) -> subprocess.CompletedProcess:
        proc = subprocess.run([str(self.hbme), *args], text=True, capture_output=True, check=False)
        if proc.returncode != 0:
            msg = proc.stderr.strip() or proc.stdout.strip() or f"exit code {proc.returncode}"
            raise RuntimeError(msg)
        return proc

    @staticmethod
    def _field(parent: ttk.Frame, row: int, label: str, var: tk.Variable, width: int = 12, widget: str = "entry",
               values: list[str] | None = None) -> ttk.Widget:
        ttk.Label(parent, text=label).grid(row=row, column=0, sticky="w", pady=2)
        if widget == "combo":
            w = ttk.Combobox(parent, textvariable=var, values=values or [], width=width, state="readonly")
        else:
            w = ttk.Entry(parent, textvariable=var, width=width)
        w.grid(row=row, column=1, sticky="ew", pady=2)
        return w

    @staticmethod
    def _figure(parent: ttk.Frame, rows: int = 1, cols: int = 2) -> tuple[Figure, list, FigureCanvasTkAgg]:
        fig = Figure(figsize=(7, 5), dpi=100, constrained_layout=True)
        axes = [fig.add_subplot(rows, cols, i + 1) for i in range(rows * cols)]
        canvas = FigureCanvasTkAgg(fig, master=parent)
        canvas.get_tk_widget().pack(fill="both", expand=True)
        return fig, axes, canvas

    def _save_copy(self, src: Path | None, title: str, ext: str) -> None:
        if src is None or not src.exists():
            messagebox.showinfo("HBME", "Nothing to save yet.")
            return
        dst = filedialog.asksaveasfilename(title=title, defaultextension=ext, initialfile=src.name)
        if dst:
            shutil.copyfile(src, dst)
            self.set_status(f"Saved {dst}")

    # ------------------------------------------------------- fingerprint tab
    def _build_fingerprint_tab(self, nb: ttk.Notebook) -> None:
        tab = ttk.Frame(nb)
        nb.add(tab, text="  Fingerprint  ")
        left = ttk.Frame(tab, padding=10)
        left.pack(side="left", fill="y")
        right = ttk.Frame(tab, padding=(0, 10, 10, 10))
        right.pack(side="left", fill="both", expand=True)

        default_img = FIXTURES / "fp_curved_whorl_500ppi.png"
        self.fp_input = tk.StringVar(value=str(default_img) if default_img.exists() else "")
        self.fp_ppi_x = tk.StringVar(value="500")
        self.fp_ppi_y = tk.StringVar(value="500")
        self.fp_patch = tk.StringVar(value="64")
        self.fp_step = tk.StringVar(value="32")
        self.fp_min_freq = tk.StringVar(value="")
        self.fp_max_freq = tk.StringVar(value="")
        self.fp_roi_label = tk.StringVar(value="ROI: full image (drag on image to crop)")
        self.fp_drag_mode = tk.StringVar(value="roi")
        self.fp_slide_vel = tk.StringVar(value="60")
        self.fp_tactile_status = tk.StringVar(value="")
        self.auto_pipeline = tk.BooleanVar(value=True)

        ttk.Label(left, text="Fingerprint spatial analysis", style="Header.TLabel").grid(row=0, column=0, columnspan=3, sticky="w", pady=(0, 8))
        ttk.Label(left, text="Image (PNG/PGM/JPG)").grid(row=1, column=0, sticky="w")
        ttk.Entry(left, textvariable=self.fp_input, width=28).grid(row=2, column=0, columnspan=2, sticky="ew")
        ttk.Button(left, text="Browse…", command=self._fp_browse).grid(row=2, column=2, padx=(4, 0))
        self._field(left, 3, "PPI X (blank = unknown)", self.fp_ppi_x)
        ttk.Button(left, text="PPI calc…", command=self._fp_ppi_calc).grid(row=3, column=2, padx=(4, 0), sticky="ew")
        self._field(left, 4, "PPI Y (blank = unknown)", self.fp_ppi_y)
        self._field(left, 5, "Patch size (px)", self.fp_patch)
        self._field(left, 6, "Patch step (px)", self.fp_step)
        self._field(left, 7, "Min freq (cyc/px, opt.)", self.fp_min_freq)
        self._field(left, 8, "Max freq (cyc/px, opt.)", self.fp_max_freq)
        ttk.Label(left, textvariable=self.fp_roi_label, foreground="#444444", wraplength=260).grid(
            row=9, column=0, columnspan=3, sticky="w", pady=(4, 2))
        mode_row = ttk.Frame(left)
        mode_row.grid(row=10, column=0, columnspan=3, sticky="ew", pady=(2, 2))
        ttk.Radiobutton(mode_row, text="Crop ROI", value="roi", variable=self.fp_drag_mode,
                        command=self._fp_drag_mode_changed).pack(side="left")
        ttk.Radiobutton(mode_row, text="Draw Scan Line", value="scan", variable=self.fp_drag_mode,
                        command=self._fp_drag_mode_changed).pack(side="left", padx=(6, 0))
        ttk.Label(mode_row, text="v:").pack(side="left", padx=(8, 2))
        ttk.Entry(mode_row, textvariable=self.fp_slide_vel, width=5).pack(side="left")
        ttk.Label(mode_row, text="mm/s").pack(side="left", padx=(2, 0))
        btn_row = ttk.Frame(left)
        btn_row.grid(row=11, column=0, columnspan=3, sticky="ew", pady=(6, 4))
        ttk.Button(btn_row, text="⚡ Auto-Run All", style="Accent.TButton", command=lambda: self.fp_auto_run_all(auto_detect=True)).pack(side="left", fill="x", expand=True)
        ttk.Button(btn_row, text="Analyze", command=self.fp_analyze).pack(side="left", padx=(4, 0))
        ttk.Button(btn_row, text="Reset ROI", command=self._fp_reset_roi).pack(side="left", padx=(4, 0))
        ttk.Checkbutton(left, text="Auto-run pipeline on load / ROI / PPI", variable=self.auto_pipeline).grid(
            row=12, column=0, columnspan=3, sticky="w", pady=(0, 2))
        ttk.Button(left, text="Save JSON report…", command=lambda: self._save_copy(self.fp_report_path, "Save fingerprint report", ".json")).grid(row=13, column=0, columnspan=3, sticky="ew")
        ttk.Button(left, text="📱 Scan from Phone Camera", command=self.snd_phone_mic).grid(row=14, column=0, columnspan=3, sticky="ew", pady=(4, 0))
        sim_row = ttk.Frame(left)
        sim_row.grid(row=15, column=0, columnspan=3, sticky="ew", pady=(4, 0))
        ttk.Button(sim_row, text="🖐 Simulate Slide → Vibration", command=self._fp_open_tactile_sim_dialog).pack(side="left", fill="x", expand=True)
        ttk.Button(sim_row, text="🌀 Load Spiral (500 PPI)", command=self._fp_load_spiral_fixture).pack(side="left", padx=(4, 0))
        ttk.Label(left, textvariable=self.fp_tactile_status, foreground="#8a006c", wraplength=275).grid(
            row=16, column=0, columnspan=3, sticky="w", pady=(3, 0))

        ttk.Label(left, text="Results", style="Header.TLabel").grid(row=17, column=0, columnspan=3, sticky="w", pady=(8, 4))
        self.fp_summary = tk.Text(left, width=38, height=11, wrap="word", relief="flat", background="#f6f6f6")
        self.fp_summary.grid(row=18, column=0, columnspan=3, sticky="nsew")
        left.columnconfigure(1, weight=1)

        self.fp_fig, self.fp_axes, self.fp_canvas = self._figure(right, 1, 2)
        for ax in self.fp_axes:
            ax.set_axis_off()
        self.fp_canvas.mpl_connect("button_press_event", self._fp_on_mouse_press)
        self.fp_canvas.mpl_connect("motion_notify_event", self._fp_on_mouse_move)
        self.fp_canvas.mpl_connect("button_release_event", self._fp_on_mouse_release)
        self.fp_canvas.draw_idle()
        if default_img.exists():
            self._fp_preview_image(default_img)

    def _fp_img_title(self) -> str:
        if self.fp_drag_mode.get() == "scan":
            return "Drag a scan line to simulate finger slide"
        if self.fp_report is not None:
            return "Ridge orientation (drag to crop ROI)"
        return "Drag to select ridge ROI"

    def _fp_drag_mode_changed(self) -> None:
        is_roi = self.fp_drag_mode.get() == "roi"
        self._fp_drag_start = None
        if self._fp_drag_artist is not None:
            try:
                self._fp_drag_artist.remove()
            except Exception:  # noqa: BLE001
                pass
            self._fp_drag_artist = None
        if self.fp_selector is not None:
            try:
                self.fp_selector.set_active(is_roi)
            except Exception:  # noqa: BLE001
                pass
        self.fp_axes[0].set_title(self._fp_img_title())
        self.fp_canvas.draw_idle()
        if is_roi:
            self.set_status("Drag on fingerprint image to crop ROI")
        else:
            self.set_status("Drag a scan line on the fingerprint image to simulate tactile slide")

    def _fp_on_mouse_press(self, event) -> None:
        if self.fp_drag_mode.get() != "scan" or event.button != 1:
            return
        if event.inaxes is not self.fp_axes[0] or event.xdata is None or event.ydata is None:
            return
        self._fp_drag_start = (float(event.xdata), float(event.ydata))
        if self._fp_drag_artist is not None:
            try:
                self._fp_drag_artist.remove()
            except Exception:  # noqa: BLE001
                pass
            self._fp_drag_artist = None
        line, = self.fp_axes[0].plot(
            [event.xdata, event.xdata],
            [event.ydata, event.ydata],
            color="#ff00c8", lw=2.0, ls="--", zorder=7,
        )
        self._fp_drag_artist = line
        self.fp_canvas.draw_idle()

    def _fp_on_mouse_move(self, event) -> None:
        if self._fp_drag_start is None or self._fp_drag_artist is None:
            return
        if event.inaxes is not self.fp_axes[0] or event.xdata is None or event.ydata is None:
            return
        x0, y0 = self._fp_drag_start
        self._fp_drag_artist.set_data([x0, float(event.xdata)], [y0, float(event.ydata)])
        self.fp_canvas.draw_idle()

    def _fp_on_mouse_release(self, event) -> None:
        if self._fp_drag_start is None:
            return
        x0, y0 = self._fp_drag_start
        self._fp_drag_start = None
        if self._fp_drag_artist is not None:
            try:
                self._fp_drag_artist.remove()
            except Exception:  # noqa: BLE001
                pass
            self._fp_drag_artist = None
        if event.xdata is None or event.ydata is None:
            self.fp_canvas.draw_idle()
            return
        x1, y1 = float(event.xdata), float(event.ydata)
        if np.hypot(x1 - x0, y1 - y0) < 16.0:
            self.set_status("Scan line too short (< 16 px) — drag a longer line across ridges")
            self.fp_canvas.draw_idle()
            return
        try:
            vel = float(self.fp_slide_vel.get().strip())
        except ValueError:
            messagebox.showerror("HBME", "Enter a valid numeric scan velocity (mm/s).")
            self.fp_canvas.draw_idle()
            return
        self.fp_run_tactile_sim(velocity_mm_s=vel, line_endpoints_px=((x0, y0), (x1, y1)), switch_tab=False)

    def _fp_attach_selector(self, ax_img) -> None:
        if self.fp_selector is not None:
            try:
                self.fp_selector.set_active(False)
            except Exception:  # noqa: BLE001
                pass
        self.fp_selector = RectangleSelector(
            ax_img,
            self._fp_on_roi_select,
            useblit=False,
            button=[1],
            minspanx=8,
            minspany=8,
            spancoords="data",
            interactive=False,
            props={"facecolor": "none", "edgecolor": "#00d4ff", "linewidth": 1.6, "linestyle": "--"},
        )
        self.fp_selector.set_active(self.fp_drag_mode.get() == "roi")

    def _fp_draw_roi_box(self, ax_img) -> None:
        if self.fp_roi_patch is not None:
            try:
                self.fp_roi_patch.remove()
            except Exception:  # noqa: BLE001
                pass
            self.fp_roi_patch = None
        if self.fp_roi is not None:
            x0, y0, x1, y1 = self.fp_roi
            self.fp_roi_patch = Rectangle(
                (x0, y0), x1 - x0, y1 - y0,
                fill=False, edgecolor="#00d4ff", linewidth=1.8, linestyle="--",
            )
            ax_img.add_patch(self.fp_roi_patch)

    def _fp_on_roi_select(self, eclick, erelease) -> None:
        if eclick.xdata is None or erelease.xdata is None or eclick.ydata is None or erelease.ydata is None:
            return
        if self.fp_img_size is None:
            return
        w, h = self.fp_img_size
        x0 = max(0, min(w, int(round(min(eclick.xdata, erelease.xdata)))))
        x1 = max(0, min(w, int(round(max(eclick.xdata, erelease.xdata)))))
        y0 = max(0, min(h, int(round(min(eclick.ydata, erelease.ydata)))))
        y1 = max(0, min(h, int(round(max(eclick.ydata, erelease.ydata)))))
        try:
            min_patch = max(32, int(self.fp_patch.get().strip()))
        except ValueError:
            min_patch = 32
        if (x1 - x0) < min_patch or (y1 - y0) < min_patch:
            self.set_status(f"ROI too small ({x1 - x0}×{y1 - y0} px); must be ≥ {min_patch}×{min_patch} px")
            return
        self.fp_roi = (x0, y0, x1, y1)
        self.fp_roi_label.set(f"ROI: ({x0}, {y0}) → ({x1}, {y1}) [{x1 - x0}×{y1 - y0} px]")
        self._fp_draw_roi_box(self.fp_axes[0])
        self.fp_canvas.draw_idle()
        if self.auto_pipeline.get():
            self.fp_auto_run_all(auto_detect=False)
        else:
            self.set_status(f"Selected ROI {x1 - x0}×{y1 - y0} px — click Analyze")

    def _fp_ppi_calc(self) -> None:
        win = tk.Toplevel(self.root)
        win.title("PPI Calculator")
        win.resizable(False, False)
        win.transient(self.root)
        frm = ttk.Frame(win, padding=12)
        frm.pack(fill="both", expand=True)

        if self.fp_roi is not None:
            default_px = str(self.fp_roi[2] - self.fp_roi[0])
        elif self._fp_detected_width_px is not None:
            default_px = str(self._fp_detected_width_px)
        else:
            default_px = "1000"
        px_var = tk.StringVar(value=default_px)
        mm_var = tk.StringVar(value="10")
        out_var = tk.StringVar(value="")

        ttk.Label(frm, text="Known length in image (pixels & mm):", style="Header.TLabel").grid(
            row=0, column=0, columnspan=2, sticky="w", pady=(0, 8))
        self._field(frm, 1, "Pixels", px_var, width=14)
        self._field(frm, 2, "Known length (mm)", mm_var, width=14)
        ttk.Label(frm, textvariable=out_var, foreground="#1f4e79").grid(
            row=3, column=0, columnspan=2, sticky="w", pady=(6, 6))

        def compute() -> float | None:
            try:
                px = float(px_var.get().strip())
                mm = float(mm_var.get().strip())
                if px <= 0.0 or mm <= 0.0:
                    raise ValueError("values must be positive")
                ppi = (px / mm) * 25.4
                out_var.set(f"PPI = ({px:.1f} / {mm:.2f}) × 25.4 = {ppi:.2f}")
                return ppi
            except ValueError:
                out_var.set("Enter positive numbers for pixels and mm.")
                return None

        def apply_ppi() -> None:
            ppi = compute()
            if ppi is not None:
                val = f"{ppi:.2f}"
                self.fp_ppi_x.set(val)
                self.fp_ppi_y.set(val)
                win.destroy()
                if self.auto_pipeline.get():
                    self.fp_auto_run_all(auto_detect=False)
                else:
                    self.set_status(f"Set PPI X/Y = {val} — click Analyze")

        brow = ttk.Frame(frm)
        brow.grid(row=4, column=0, columnspan=2, sticky="ew", pady=(4, 0))
        ttk.Button(brow, text="Calculate", command=compute).pack(side="left", fill="x", expand=True)
        ttk.Button(brow, text="Apply to PPI X/Y", style="Accent.TButton", command=apply_ppi).pack(
            side="left", fill="x", expand=True, padx=(6, 0))
        compute()

    def _fp_draw_sim_line(self, ax_img) -> None:
        if self.fp_sim_line is not None:
            (x0, y0), (x1, y1) = self.fp_sim_line
            ax_img.plot([x0, x1], [y0, y1], color="#ff00c8", lw=2.0, ls="--", zorder=5)
            ax_img.plot([x0, x1], [y0, y1], marker="o", ms=5, color="#ff00c8", ls="None", zorder=6)

    def _fp_reset_roi(self) -> None:
        self.fp_roi = None
        self.fp_sim_line = None
        self.fp_roi_label.set("ROI: full image (drag on image to crop)")
        path_str = self.fp_input.get().strip()
        if path_str and Path(path_str).is_file():
            self._fp_preview_image(Path(path_str))
        self.set_status("ROI reset to full image")

    def _fp_preview_image(self, img_path: Path) -> None:
        try:
            with Image.open(img_path) as im:
                gray = ImageOps.exif_transpose(im).convert("L")
                pix = np.asarray(gray)
        except Exception:  # noqa: BLE001
            return
        self.fp_img_size = (pix.shape[1], pix.shape[0])
        ax_img = self.fp_axes[0]
        ax_img.clear()
        self.fp_roi_patch = None
        ax_img.imshow(pix, cmap="gray", interpolation="nearest")
        ax_img.set_xlim(-0.5, pix.shape[1] - 0.5)
        ax_img.set_ylim(pix.shape[0] - 0.5, -0.5)
        ax_img.set_title(self._fp_img_title())
        ax_img.set_axis_off()
        self._fp_draw_roi_box(ax_img)
        self._fp_draw_sim_line(ax_img)
        self._fp_attach_selector(ax_img)
        self.fp_canvas.draw_idle()

    def _fp_browse(self) -> None:
        path = filedialog.askopenfilename(
            title="Select fingerprint image",
            initialdir=str(FIXTURES if FIXTURES.exists() else Path.home()),
            filetypes=[("Images", "*.png *.pgm *.jpg *.jpeg *.bmp *.tif *.tiff *.webp"), ("All files", "*")],
        )
        if path:
            self.fp_load_image_defaults(Path(path))
            if self.auto_pipeline.get():
                self.fp_auto_run_all(auto_detect=True)

    def fp_load_image_defaults(self, img_path: Path) -> None:
        self.fp_input.set(str(img_path))
        self.fp_roi = None
        self.fp_report_roi = None
        self.fp_report = None
        self.fp_sim_line = None
        self._fp_detected_width_px = None
        self.fp_tactile_status.set("")
        self.fp_roi_label.set("ROI: full image (drag on image to crop)")
        if img_path.suffix.lower() not in {".png", ".pgm"}:
            self.fp_ppi_x.set("")
            self.fp_ppi_y.set("")
        try:
            with Image.open(img_path) as im:
                gray = ImageOps.exif_transpose(im)
                w, h = gray.size
            if max(w, h) > 1000:
                self.fp_patch.set("128")
                self.fp_step.set("64")
        except Exception:  # noqa: BLE001
            pass
        self._fp_preview_image(img_path)

    def _fp_load_spiral_fixture(self) -> None:
        spiral_path = FIXTURES / "fp_archimedean_spiral_500ppi.png"
        if not spiral_path.is_file():
            messagebox.showwarning(
                "HBME",
                f"Spiral fixture not found:\n{spiral_path}\n\n"
                "Run: python3 tools/python/generate_fixtures.py --out tests/fixtures/generated",
            )
            return
        self.fp_load_image_defaults(spiral_path)
        self.fp_ppi_x.set("500")
        self.fp_ppi_y.set("500")
        self.fp_patch.set("64")
        self.fp_step.set("32")
        if self.auto_pipeline.get():
            self.fp_auto_run_all(auto_detect=True)
        else:
            self.fp_analyze()

    def fp_auto_run_all(self, auto_detect: bool = True) -> None:
        """Automatically detect ROI/band/patch, analyze FP, and (if PPI known) run tactile + synth."""
        img_str = self.fp_input.get().strip()
        if not img_str or not Path(img_str).is_file():
            if self.sync:
                raise ValueError("No fingerprint image selected.")
            messagebox.showwarning("HBME", "Load a fingerprint image first.")
            return
        src_path = Path(img_str)

        if auto_detect:
            det = auto_detect_fp_params(src_path)
            roi = det["roi"]  # type: ignore[assignment]
            self.fp_roi = roi
            self._fp_detected_width_px = int(det["print_width_px"])
            if roi is not None:
                x0, y0, x1, y1 = roi
                self.fp_roi_label.set(f"Auto ROI: ({x0}, {y0}) → ({x1}, {y1}) [{x1 - x0}×{y1 - y0} px]")
            else:
                self.fp_roi_label.set("ROI: full image (auto-selected)")
            self.fp_patch.set(str(det["patch_size"]))
            self.fp_step.set(str(det["patch_step"]))
            self.fp_min_freq.set(f"{det['min_freq']:.4g}" if det["min_freq"] else "")
            self.fp_max_freq.set(f"{det['max_freq']:.4g}" if det["max_freq"] else "")

        def after_fp(fp_rep: dict) -> None:
            s = fp_rep.get("summary", {})
            inp = fp_rep.get("input", {})
            if s.get("physical_scale_available") and self._fp_parse_valid_ppi() is None:
                # Populate PPI box only when the file itself carried verified PNG pHYs scale.
                if inp.get("ppi_x") and inp.get("ppi_y"):
                    self.fp_ppi_x.set(f"{float(inp['ppi_x']):.2f}")
                    self.fp_ppi_y.set(f"{float(inp['ppi_y']):.2f}")

            if not s.get("physical_scale_available") or self._fp_parse_valid_ppi() is None:
                f_px = float(s.get("median_ridge_frequency_cycles_per_px", 0.0))
                w_hint = self._fp_detected_width_px or (self.fp_img_size[0] if self.fp_img_size else 1000)
                self.fp_tactile_status.set(
                    f"Auto-analyzed: {f_px:.4f} cyc/px ({1.0/max(f_px, 1e-6):.1f} px/ridge). "
                    f"Enter PPI (or 'PPI calc…', ~{w_hint} px wide) to auto-run vibration & sound."
                )
                self.set_status(
                    f"Auto-pipeline paused at PPI calibration ({f_px:.4f} cyc/px; no physical scale invented)"
                )
                return

            f_mm = float(s.get("median_ridge_frequency_cycles_per_mm", 0.0))
            try:
                vel = float(self.fp_slide_vel.get().strip())
            except ValueError:
                vel = 60.0
                self.fp_slide_vel.set("60")
            img_sz = self.fp_img_size or (320, 320)
            line = auto_pick_scan_line(fp_rep, self.fp_report_roi, img_sz)

            def after_vib(vib_rep: dict) -> None:
                peak_hz = float(vib_rep["channels"][0]["dominant_frequency_hz"]) if vib_rep.get("channels") else 0.0
                self.snd_source.set("vibration")
                self.snd_mode.set("sound")
                self._snd_source_changed()

                def after_snd(srep: dict) -> None:
                    self.set_status(
                        f"Auto-pipeline complete: {f_mm:.2f} cyc/mm → [SIMULATED] {peak_hz:.1f} Hz "
                        f"→ {srep['waveform']} WAV ready (Sound tab)"
                    )

                self.snd_generate(play=False, on_complete=after_snd)

            self.fp_run_tactile_sim(
                velocity_mm_s=vel,
                line_endpoints_px=line,
                switch_tab=False,
                on_complete=after_vib,
            )

        self.fp_analyze(on_complete=after_fp)

    def _fp_parse_valid_ppi(self) -> tuple[float, float] | None:
        px_s = self.fp_ppi_x.get().strip()
        py_s = self.fp_ppi_y.get().strip()
        if not px_s or not py_s:
            return None
        try:
            px, py = float(px_s), float(py_s)
        except ValueError:
            return None
        if px <= 0.0 or py <= 0.0:
            return None
        return px, py

    def _fp_open_tactile_sim_dialog(self) -> None:
        img_str = self.fp_input.get().strip()
        if not img_str or not Path(img_str).is_file():
            messagebox.showwarning("HBME", "Load a fingerprint image first.")
            return
        if self._fp_parse_valid_ppi() is None:
            messagebox.showwarning(
                "HBME — Calibrated PPI Required",
                "The sliding-finger tactile simulator needs known physical scale (PPI X and PPI Y) "
                "to convert ridge spacing into physical motion (mm/s → Hz).\n\n"
                "• Enter calibrated PPI X / PPI Y (or click 'PPI calc…'), or\n"
                "• Click '🌀 Load Spiral (500 PPI)' to test with the synthetic Archimedean spiral.",
            )
            return

        win = tk.Toplevel(self.root)
        win.title("Virtual Sliding-Finger Tactile Simulator")
        win.resizable(False, False)
        win.transient(self.root)
        frm = ttk.Frame(win, padding=12)
        frm.pack(fill="both", expand=True)

        vel_var = tk.StringVar(value="60")
        ang_var = tk.StringVar(value="0")
        off_var = tk.StringVar(value="0.0")

        ttk.Label(frm, text="Simulate fingertip slide → Vibration (Welch PSD)", style="Header.TLabel").grid(
            row=0, column=0, columnspan=2, sticky="w", pady=(0, 6))
        self._field(frm, 1, "Scan velocity (mm/s)", vel_var, width=14)
        self._field(frm, 2, "Scan angle (deg, 0=horiz)", ang_var, width=14)
        self._field(frm, 3, "Line offset (-0.8..+0.8)", off_var, width=14)
        info = (
            "Physics: f_tactile = f_spatial × |sin(θ_ridge − α)| × v\n"
            "Output is a SIMULATED normal acceleration waveform (m/s²), "
            "not a real accelerometer recording."
        )
        ttk.Label(frm, text=info, foreground="#555555", wraplength=320).grid(
            row=4, column=0, columnspan=2, sticky="w", pady=(8, 8))

        def run() -> None:
            try:
                vel = float(vel_var.get().strip())
                ang = float(ang_var.get().strip())
                off = float(off_var.get().strip())
            except ValueError as exc:
                messagebox.showerror("HBME", f"Invalid parameter: {exc}", parent=win)
                return
            win.destroy()
            self.fp_run_tactile_sim(velocity_mm_s=vel, angle_deg=ang, offset_frac=off)

        brow = ttk.Frame(frm)
        brow.grid(row=5, column=0, columnspan=2, sticky="ew")
        ttk.Button(brow, text="Run Simulation", style="Accent.TButton", command=run).pack(side="left", fill="x", expand=True)
        ttk.Button(brow, text="Cancel", command=win.destroy).pack(side="left", padx=(6, 0))

    def fp_run_tactile_sim(
        self,
        velocity_mm_s: float = 60.0,
        angle_deg: float = 0.0,
        offset_frac: float = 0.0,
        line_endpoints_px: tuple[tuple[float, float], tuple[float, float]] | None = None,
        switch_tab: bool = True,
        on_complete: Callable[[dict], None] | None = None,
    ) -> dict[str, object] | None:
        img_str = self.fp_input.get().strip()
        if not img_str or not Path(img_str).is_file():
            if self.sync:
                raise ValueError("No fingerprint image selected.")
            messagebox.showwarning("HBME", "Load a fingerprint image first.")
            return None
        ppi = self._fp_parse_valid_ppi()
        if ppi is None:
            msg = (
                "Calibrated PPI X and PPI Y are required for tactile simulation. "
                "Enter PPI, use 'PPI calc…', or click '🌀 Load Spiral (500 PPI)'."
            )
            if self.sync:
                raise ValueError(msg)
            messagebox.showwarning("HBME — Calibrated PPI Required", msg)
            return None

        ppi_x, ppi_y = ppi
        out_csv = self.workdir / "sim_tactile_slide.csv"
        try:
            sim = simulate_tactile_slide(
                image_path=Path(img_str),
                out_csv=out_csv,
                ppi_x=ppi_x,
                ppi_y=ppi_y,
                velocity_mm_s=velocity_mm_s,
                angle_deg=angle_deg,
                offset_frac=offset_frac,
                sample_rate_hz=2000.0,
                roi=None if line_endpoints_px is not None else self.fp_report_roi,
                line_endpoints_px=line_endpoints_px,
            )
        except ValueError as exc:
            if self.sync:
                raise
            messagebox.showerror("HBME — Tactile Simulator", str(exc))
            return None

        self.fp_sim_line = (sim["line_start_px"], sim["line_end_px"])  # type: ignore[assignment]
        if self.fp_report is not None:
            self._fp_render(Path(img_str), self.fp_report, self.fp_report_roi)
        else:
            self._fp_preview_image(Path(img_str))

        sim_ang = float(sim["angle_deg"])
        self.vib_input.set(str(sim["csv_path"]))
        self.vib_fs.set(f"{sim['sample_rate_hz']:.6g}")
        self.vib_units.set("m/s2")
        self.vib_channels.set("ax")
        self.vib_seg.set(str(sim["recommended_segment_length"]))
        self.vib_detrend.set("mean")
        if switch_tab and not self.sync:
            self.nb.select(1)

        def after_vib(rep: dict) -> None:
            peak_note = ""
            if rep.get("channels"):
                peak_hz = float(rep["channels"][0]["dominant_frequency_hz"])
                peak_note = f", Welch peak {peak_hz:.2f} Hz"
                self.fp_tactile_status.set(
                    f"[SIMULATED] peak {peak_hz:.2f} Hz @ {velocity_mm_s:.0f} mm/s (angle {sim_ang:.1f}°)"
                )
            self.set_status(
                f"[SIMULATED tactile slide] v={velocity_mm_s:.1f} mm/s, angle={sim_ang:.1f}°{peak_note} "
                "(derived from image, not a physical sensor)"
            )
            if on_complete is not None:
                on_complete(rep)

        self.vib_analyze(on_complete=after_vib)
        return sim

    def _fp_freq_band_args(self, patch_size: int) -> list[str]:
        min_s = self.fp_min_freq.get().strip()
        max_s = self.fp_max_freq.get().strip()
        min_v = float(min_s) if min_s else 0.0
        max_v = float(max_s) if max_s else 0.0
        if min_v == 0.0 and max_v == 0.0:
            return []
        if min_v > 0.0 and max_v == 0.0:
            max_v = 0.45
        elif max_v > 0.0 and min_v == 0.0:
            min_v = min(2.0 / float(max(patch_size, 32)), max_v * 0.5)
        return ["--min-freq", f"{min_v:.6g}", "--max-freq", f"{max_v:.6g}"]

    def fp_analyze(self, on_complete: Callable[[dict], None] | None = None) -> None:
        img = self.fp_input.get().strip()
        if not img:
            messagebox.showwarning("HBME", "Choose an image first.")
            return
        src_path = Path(img)
        roi = self.fp_roi
        patch_str = self.fp_patch.get().strip()
        step_str = self.fp_step.get().strip()
        px, py = self.fp_ppi_x.get().strip(), self.fp_ppi_y.get().strip()
        try:
            patch_int = int(patch_str)
            band_args = self._fp_freq_band_args(patch_int)
        except ValueError as exc:
            messagebox.showerror("HBME", f"Invalid numeric parameter: {exc}")
            return
        out = self.workdir / "fingerprint_report.json"

        def work() -> dict:
            cli_input = src_path
            if roi is not None or src_path.suffix.lower() not in {".png", ".pgm"}:
                cli_input = self.workdir / "fp_input.png"
                with Image.open(src_path) as im:
                    save_kwargs: dict[str, object] = {}
                    # Preserve embedded DPI only when source was a PNG with pHYs metadata.
                    if src_path.suffix.lower() == ".png" and "dpi" in im.info:
                        save_kwargs["dpi"] = im.info["dpi"]
                    gray = ImageOps.exif_transpose(im).convert("L")
                    if roi is not None:
                        x0, y0, x1, y1 = roi
                        gray = gray.crop((x0, y0, x1, y1))
                    gray.save(cli_input, format="PNG", **save_kwargs)
            args = ["fingerprint", "analyze", "--input", str(cli_input),
                    "--patch-size", patch_str,
                    "--patch-step", step_str,
                    "--json", str(out)]
            args += band_args
            if px or py:
                args += ["--ppi-x", px, "--ppi-y", py]
            self.cli(args)
            return json.loads(out.read_text(encoding="utf-8"))

        def done(report: object) -> None:
            assert isinstance(report, dict)
            self.fp_report, self.fp_report_path = report, out
            self.fp_report_roi = roi
            self._fp_render(src_path, report, roi)
            self.set_status("Fingerprint analysis complete")
            if on_complete is not None:
                on_complete(report)

        self.run_job("Analyzing fingerprint", work, done)

    def _fp_render(self, img_path: Path, rep: dict, roi: tuple[int, int, int, int] | None = None) -> None:
        s, q = rep["summary"], rep.get("quality", {})
        opts = rep.get("options", {})
        ox, oy = (roi[0], roi[1]) if roi is not None else (0, 0)
        lines = [
            f"Patches valid: {s['valid_patch_count']} / {s['patch_count']}",
            f"Valid area: {s['valid_area_percent']:.1f} %",
            f"Median ridge freq: {s['median_ridge_frequency_cycles_per_px']:.4f} cycles/px",
        ]
        if roi is not None:
            lines.insert(0, f"ROI: {roi[2] - roi[0]}×{roi[3] - roi[1]} px @ ({ox}, {oy})")
        min_f = opts.get("min_ridge_cycles_per_px", 0.0)
        max_f = opts.get("max_ridge_cycles_per_px", 0.0)
        if min_f > 0.0 or max_f > 0.0:
            lines.append(f"Freq band: [{min_f:.4g}, {max_f:.4g}] cycles/px")
        if s.get("physical_scale_available"):
            lines.append(f"Median ridge freq: {s['median_ridge_frequency_cycles_per_mm']:.3f} cycles/mm")
            lines.append(f"Mean ridge spacing: {1.0 / s['median_ridge_frequency_cycles_per_mm']:.3f} mm")
        else:
            lines.append("Physical scale unknown → cycles/mm not reported")
        if q:
            oc = q.get("orientation_continuity")
            oc_str = "N/A" if oc is None else f"{oc:.2f}"
            lines += ["", f"Quality grade: {q['grade']} (score {q['overall_score']:.2f})",
                      f"Contrast p10–p90: {q['contrast_p10_p90']:.0f}",
                      f"Foreground: {100 * q['foreground_fraction']:.0f} %",
                      f"Coherence: {q['mean_gradient_coherence']:.2f}",
                      f"Orientation continuity: {oc_str}"]
        lines += ["", "Spatial frequency (cycles/mm) is not a body", "frequency in Hz."]
        self.fp_summary.delete("1.0", "end")
        self.fp_summary.insert("1.0", "\n".join(lines))

        ax_img, ax_hist = self.fp_axes
        ax_img.clear()
        ax_hist.clear()
        self.fp_roi_patch = None
        pix = np.asarray(ImageOps.exif_transpose(Image.open(img_path)).convert("L"))
        self.fp_img_size = (pix.shape[1], pix.shape[0])
        ax_img.imshow(pix, cmap="gray", interpolation="nearest")
        ax_img.set_xlim(-0.5, pix.shape[1] - 0.5)
        ax_img.set_ylim(pix.shape[0] - 0.5, -0.5)
        ax_img.set_title(self._fp_img_title())
        ax_img.set_axis_off()
        self._fp_draw_roi_box(ax_img)
        self._fp_draw_sim_line(ax_img)
        for p in rep["patches"]:
            cx = ox + p["x_px"] + p["width_px"] / 2.0
            cy = oy + p["y_px"] + p["height_px"] / 2.0
            if p["valid"]:
                th = np.radians(p["ridge_orientation_deg"])
                half = 0.38 * p["width_px"]
                dx, dy = half * np.cos(th), half * np.sin(th)
                ax_img.plot([cx - dx, cx + dx], [cy - dy, cy + dy], color="#ff7f0e", lw=1.6)
            else:
                ax_img.plot(cx, cy, marker="x", color="#d62728", ms=5)
        self._fp_attach_selector(ax_img)

        use_mm = bool(s.get("physical_scale_available"))
        key = "ridge_frequency_cycles_per_mm" if use_mm else "ridge_frequency_cycles_per_px"
        vals = [p[key] for p in rep["patches"] if p["valid"] and key in p]
        ax_hist.set_axis_on()
        if vals:
            ax_hist.hist(vals, bins=min(20, max(5, len(vals) // 3)), color="#1f77b4", edgecolor="white")
        ax_hist.set_title("Ridge spatial frequency")
        ax_hist.set_xlabel("cycles/mm" if use_mm else "cycles/pixel")
        ax_hist.set_ylabel("Valid patches")
        self.fp_canvas.draw_idle()

    # --------------------------------------------------------- vibration tab
    def _build_vibration_tab(self, nb: ttk.Notebook) -> None:
        tab = ttk.Frame(nb)
        nb.add(tab, text="  Vibration  ")
        left = ttk.Frame(tab, padding=10)
        left.pack(side="left", fill="y")
        right = ttk.Frame(tab, padding=(0, 10, 10, 10))
        right.pack(side="left", fill="both", expand=True)

        default_csv = FIXTURES / "vib_3axis_m_s2.csv"
        self.vib_input = tk.StringVar(value=str(default_csv) if default_csv.exists() else "")
        self.vib_fs = tk.StringVar(value="1000")
        self.vib_units = tk.StringVar(value="m/s2")
        self.vib_channels = tk.StringVar(value="ax,ay,az")
        self.vib_seg = tk.StringVar(value="1024")
        self.vib_window = tk.StringVar(value="hann")
        self.vib_detrend = tk.StringVar(value="mean")

        ttk.Label(left, text="Mechanical vibration (Welch PSD)", style="Header.TLabel").grid(row=0, column=0, columnspan=3, sticky="w", pady=(0, 8))
        ttk.Label(left, text="Calibrated CSV").grid(row=1, column=0, sticky="w")
        ttk.Entry(left, textvariable=self.vib_input, width=28).grid(row=2, column=0, columnspan=2, sticky="ew")
        ttk.Button(left, text="Browse…", command=self._vib_browse).grid(row=2, column=2, padx=(4, 0))
        self._field(left, 3, "Sample rate (Hz)", self.vib_fs)
        self._field(left, 4, "Source units", self.vib_units, widget="combo", values=["m/s2", "g"])
        self._field(left, 5, "Channels", self.vib_channels)
        self._field(left, 6, "Segment length", self.vib_seg)
        self._field(left, 7, "Window", self.vib_window, widget="combo", values=["hann", "hamming", "rectangular"])
        self._field(left, 8, "Detrend", self.vib_detrend, widget="combo", values=["mean", "linear", "none"])
        ttk.Button(left, text="Analyze", style="Accent.TButton", command=self.vib_analyze).grid(row=9, column=0, columnspan=3, sticky="ew", pady=(10, 4))
        ttk.Button(left, text="Send peak to Sound tab", command=self._vib_to_sound).grid(row=10, column=0, columnspan=3, sticky="ew")
        ttk.Button(left, text="Save JSON report…", command=lambda: self._save_copy(self.vib_report_path, "Save vibration report", ".json")).grid(row=11, column=0, columnspan=3, sticky="ew", pady=(4, 0))
        ttk.Button(left, text="📱 Measure from Phone Accel", command=self.snd_phone_mic).grid(row=12, column=0, columnspan=3, sticky="ew", pady=(4, 0))
        self.vib_live_btn = ttk.Button(left, text="🎙 Live Mic Spectrogram", command=self._vib_toggle_live_spec)
        self.vib_live_btn.grid(row=13, column=0, columnspan=3, sticky="ew", pady=(4, 0))

        ttk.Label(left, text="Results", style="Header.TLabel").grid(row=14, column=0, columnspan=3, sticky="w", pady=(12, 4))
        self.vib_summary = tk.Text(left, width=38, height=12, wrap="word", relief="flat", background="#f6f6f6")
        self.vib_summary.grid(row=15, column=0, columnspan=3, sticky="nsew")
        left.columnconfigure(1, weight=1)

        self.vib_fig, self.vib_axes, self.vib_canvas = self._figure(right, 2, 1)
        self.vib_axes[0].set_title("Power spectral density")
        self.vib_axes[1].set_title("Time-frequency spectrogram (STFT)")
        self.vib_canvas.draw_idle()

    def _vib_browse(self) -> None:
        path = filedialog.askopenfilename(
            title="Select vibration CSV",
            initialdir=str(FIXTURES if FIXTURES.exists() else Path.home()),
            filetypes=[("CSV", "*.csv"), ("All files", "*")],
        )
        if path:
            self.vib_input.set(path)

    def vib_analyze(self, on_complete: Callable[[dict], None] | None = None) -> None:
        self.stop_live_spectrogram()
        csv = self.vib_input.get().strip()
        if not csv:
            messagebox.showwarning("HBME", "Choose a CSV file first.")
            return
        fs_str = self.vib_fs.get().strip()
        units_str = self.vib_units.get()
        seg_str = self.vib_seg.get().strip()
        win_str = self.vib_window.get()
        det_str = self.vib_detrend.get()
        ch_str = self.vib_channels.get().strip()
        out = self.workdir / "vibration_report.json"
        args = ["vibration", "analyze", "--input", csv,
                "--sample-rate", fs_str,
                "--units", units_str,
                "--segment-length", seg_str,
                "--window", win_str,
                "--detrend", det_str,
                "--json", str(out)]
        if ch_str:
            args += ["--channels", ch_str]

        def work() -> dict:
            self.cli(args)
            return json.loads(out.read_text(encoding="utf-8"))

        def done(report: object) -> None:
            assert isinstance(report, dict)
            self.vib_report, self.vib_report_path = report, out
            self._vib_render(report, csv_path=Path(csv), units=units_str)
            self.set_status("Vibration analysis complete")
            if on_complete is not None:
                on_complete(report)

        self.run_job("Analyzing vibration", work, done)

    def _vib_render(self, rep: dict, csv_path: Path | None = None, units: str | None = None) -> None:
        s = rep["summary"]
        q = rep.get("quality", {})
        lines = [f"Δf = {s['frequency_resolution_hz']:.4g} Hz   Nyquist = {s['nyquist_frequency_hz']:.4g} Hz",
                 f"Welch segments: {s['segment_count']}", ""]
        for i, ch in enumerate(rep["channels"]):
            grade = q.get("channels", [{}] * (i + 1))[i].get("grade", "-") if q else "-"
            lines += [f"[{ch['name']}]  quality {grade}",
                      f"  Peak: {ch['dominant_frequency_hz']:.3f} Hz",
                      f"  RMS: {ch['rms_acceleration_m_s2']:.4f} m/s²",
                      f"  Peak |a|: {ch['peak_absolute_acceleration_m_s2']:.4f} m/s²",
                      f"  Crest factor: {ch['crest_factor']:.3f}"]
        self.vib_summary.delete("1.0", "end")
        self.vib_summary.insert("1.0", "\n".join(lines))

        ax = self.vib_axes[0]
        ax_sp = self.vib_axes[1]
        ax.clear()
        ax_sp.clear()
        f = np.asarray(rep["frequency_hz"])
        for ch in rep["channels"]:
            psd = np.maximum(np.asarray(ch["psd_m_s4_per_hz"]), 1e-20)
            line, = ax.semilogy(f, psd, lw=1.2, label=f"{ch['name']} ({ch['dominant_frequency_hz']:.2f} Hz)")
            ax.axvline(ch["dominant_frequency_hz"], color=line.get_color(), ls=":", lw=0.8)
        ax.set_title("Welch power spectral density")
        ax.set_xlabel("Frequency (Hz)")
        ax.set_ylabel("PSD ((m/s²)²/Hz)")
        ax.grid(True, which="both", alpha=0.3)
        ax.legend()

        # Render STFT time-frequency spectrogram for the first channel.
        src_csv = csv_path
        if src_csv is None:
            cand = self.vib_input.get().strip()
            src_csv = Path(cand) if cand else None
        src_units = units or self.vib_units.get()
        fs_hz = float(rep.get("input", {}).get("sample_rate_hz", 0.0)) or float(s["nyquist_frequency_hz"]) * 2.0
        spec_drawn = False
        if src_csv is not None and src_csv.is_file() and rep.get("channels"):
            try:
                data = np.genfromtxt(src_csv, delimiter=",", names=True)
                cols = [n for n in (data.dtype.names or ()) if n != "time_s"]
                ch0_name = rep["channels"][0]["name"]
                chosen = cols[0] if cols else None
                for col in cols:
                    if col == ch0_name or col.startswith(f"{ch0_name}_"):
                        chosen = col
                        break
                if chosen is not None:
                    sig = np.atleast_1d(np.asarray(data[chosen], dtype=np.float64))
                    if src_units == "g":
                        sig = sig * 9.80665
                    nperseg = min(int(rep.get("options", {}).get("segment_length", 256)), max(32, sig.size // 2))
                    if sig.size >= 32:
                        ts, fs_bins, spec_db = compute_stft_db(sig, fs_hz, nperseg=nperseg)
                        t_end = float(sig.size) / fs_hz
                        ax_sp.imshow(
                            spec_db,
                            origin="lower",
                            aspect="auto",
                            extent=(0.0, t_end, float(fs_bins[0]), float(fs_bins[-1])),
                            vmin=-65.0,
                            vmax=0.0,
                            cmap="viridis",
                        )
                        peak_hz = float(rep["channels"][0]["dominant_frequency_hz"])
                        ax_sp.axhline(peak_hz, color="#ffdf4d", ls="--", lw=1.0, alpha=0.85)
                        ax_sp.set_title(f"Time-frequency spectrogram (STFT dB) — {ch0_name}")
                        ax_sp.set_xlabel("Time (s)")
                        ax_sp.set_ylabel("Frequency (Hz)")
                        spec_drawn = True
            except Exception as exc:  # noqa: BLE001
                ax_sp.text(0.5, 0.5, f"Spectrogram unavailable: {exc}", ha="center", va="center", transform=ax_sp.transAxes)
                ax_sp.set_axis_off()
                spec_drawn = True
        if not spec_drawn:
            ax_sp.set_title("Time-frequency spectrogram (STFT)")
            ax_sp.text(0.5, 0.5, "Load and analyze a CSV signal to view its spectrogram", ha="center", va="center", transform=ax_sp.transAxes)
            ax_sp.set_axis_off()
        self.vib_canvas.draw_idle()

    def _vib_toggle_live_spec(self) -> None:
        if self.vib_live_active:
            self.stop_live_spectrogram()
            return
        cmd = find_raw_mic_cmd(int(self._vib_live_fs))
        if cmd is None:
            messagebox.showwarning("HBME", "No raw microphone recorder found (pw-record or arecord).")
            return
        self.stop_audio()
        self._vib_live_stop = threading.Event()
        stop_ev = self._vib_live_stop
        with self._vib_live_lock:
            self._vib_live_buf.fill(0.0)
            self._vib_live_filled = 0
        try:
            proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        except Exception as exc:  # noqa: BLE001
            messagebox.showerror("HBME", f"Failed to start live microphone stream: {exc}")
            return
        self._vib_live_proc = proc
        self.vib_live_active = True
        self.vib_live_btn.configure(text="■ Stop Live Spectrogram")

        def reader() -> None:
            stream = proc.stdout
            if stream is None:
                return
            chunk_bytes = 1024 * 2
            while not stop_ev.is_set():
                try:
                    raw = stream.read(chunk_bytes)
                except (OSError, ValueError):
                    break
                if not raw:
                    break
                usable = (len(raw) // 2) * 2
                if usable == 0:
                    continue
                samples = np.frombuffer(raw[:usable], dtype="<i2").astype(np.float64) / 32768.0
                n = samples.size
                with self._vib_live_lock:
                    blen = self._vib_live_buf.size
                    if n >= blen:
                        self._vib_live_buf[:] = samples[-blen:]
                        self._vib_live_filled = blen
                    else:
                        self._vib_live_buf[:-n] = self._vib_live_buf[n:]
                        self._vib_live_buf[-n:] = samples
                        self._vib_live_filled = min(blen, self._vib_live_filled + n)

        self._vib_live_thread = threading.Thread(target=reader, daemon=True)
        self._vib_live_thread.start()
        self.set_status(
            f"[LIVE MIC] Streaming acoustic spectrogram via {cmd[0]} — uncalibrated relative amplitude (NOT accelerometer m/s²)"
        )
        self._vib_live_tick()

    def _vib_live_tick(self) -> None:
        if not self.vib_live_active:
            return
        with self._vib_live_lock:
            filled = self._vib_live_filled
            snap = self._vib_live_buf[-filled:].copy() if filled >= 512 else None
        if snap is not None:
            fs = self._vib_live_fs
            win_len = min(snap.size, 4096)
            tail = snap[-win_len:]
            tail = tail - np.mean(tail)
            w = np.hanning(win_len)
            spec = np.abs(np.fft.rfft(tail * w)) / (float(np.sum(w)) or 1.0)
            freqs = np.fft.rfftfreq(win_len, d=1.0 / fs)
            mask = freqs <= 2000.0
            f_sub = freqs[mask]
            s_db = 20.0 * np.log10(np.maximum(spec[mask], 1e-6))
            peak_hz = float(f_sub[int(np.argmax(spec[mask]))]) if f_sub.size > 0 else 0.0

            ax_f, ax_sp = self.vib_axes
            ax_f.clear()
            ax_sp.clear()
            ax_f.plot(f_sub, s_db, lw=1.0, color="#1f77b4")
            ax_f.axvline(peak_hz, color="#d62728", ls=":", lw=0.9, label=f"Peak {peak_hz:.1f} Hz")
            ax_f.set_xlim(0.0, 2000.0)
            ax_f.set_ylim(-90.0, 0.0)
            ax_f.set_title("[LIVE MIC ACOUSTIC SPECTRUM — uncalibrated relative amplitude, NOT accelerometer m/s²]")
            ax_f.set_xlabel("Frequency (Hz)")
            ax_f.set_ylabel("dBFS (rel)")
            ax_f.grid(True, alpha=0.3)
            ax_f.legend(loc="upper right")

            ts, fb, sp_db = compute_stft_db(snap, fs, nperseg=512, noverlap=384)
            fmask = fb <= 2000.0
            t_span = float(snap.size) / fs
            ax_sp.imshow(
                sp_db[fmask, :],
                origin="lower",
                aspect="auto",
                extent=(-t_span, 0.0, float(fb[fmask][0]), float(fb[fmask][-1])),
                vmin=-65.0,
                vmax=0.0,
                cmap="viridis",
            )
            ax_sp.set_title("[LIVE MIC ACOUSTIC SPECTROGRAM — uncalibrated relative amplitude, NOT accelerometer m/s²]")
            ax_sp.set_xlabel("Time relative to now (s)")
            ax_sp.set_ylabel("Frequency (Hz)")
            self.vib_canvas.draw_idle()
        self._vib_live_after_id = self.root.after(120, self._vib_live_tick)

    def stop_live_spectrogram(self) -> None:
        was_active = self.vib_live_active
        self.vib_live_active = False
        self._vib_live_stop.set()
        if self._vib_live_after_id is not None:
            try:
                self.root.after_cancel(self._vib_live_after_id)
            except Exception:  # noqa: BLE001
                pass
            self._vib_live_after_id = None
        proc = self._vib_live_proc
        self._vib_live_proc = None
        if proc is not None:
            if proc.stdout is not None:
                try:
                    proc.stdout.close()
                except Exception:  # noqa: BLE001
                    pass
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=1.0)
                except subprocess.TimeoutExpired:
                    proc.kill()
        thr = self._vib_live_thread
        self._vib_live_thread = None
        if thr is not None and thr.is_alive():
            thr.join(timeout=1.0)
        if hasattr(self, "vib_live_btn"):
            self.vib_live_btn.configure(text="🎙 Live Mic Spectrogram")
        if was_active:
            self.set_status("Live microphone spectrogram stopped")

    def _vib_to_sound(self) -> None:
        if not self.vib_report:
            messagebox.showinfo("HBME", "Run a vibration analysis first.")
            return
        self.snd_source.set("vibration")
        self._snd_source_changed()
        self.nb.select(2)

    # ------------------------------------------------------------- sound tab
    def _build_sound_tab(self, nb: ttk.Notebook) -> None:
        tab = ttk.Frame(nb)
        nb.add(tab, text="  Sound & Vibration Synth  ")
        left = ttk.Frame(tab, padding=10)
        left.pack(side="left", fill="y")
        right = ttk.Frame(tab, padding=(0, 10, 10, 10))
        right.pack(side="left", fill="both", expand=True)

        self.snd_source = tk.StringVar(value="direct")
        self.snd_freq = tk.StringVar(value="432")
        self.snd_scan_v = tk.StringVar(value="100")
        self.snd_mode = tk.StringVar(value="sound")
        self.snd_preset = tk.StringVar(value="warm-bowl")
        self.snd_duration = tk.StringVar(value="10")
        self.snd_amp = tk.DoubleVar(value=0.45)
        self.snd_beat = tk.StringVar(value="")
        self.snd_breath = tk.StringVar(value="")
        self.snd_loop = tk.BooleanVar(value=False)
        self.snd_freq_label = tk.StringVar(value="")

        ttk.Label(left, text="Frequency source", style="Header.TLabel").grid(row=0, column=0, columnspan=2, sticky="w", pady=(0, 4))
        ttk.Radiobutton(left, text="Direct frequency (Hz)", value="direct", variable=self.snd_source, command=self._snd_source_changed).grid(row=1, column=0, columnspan=2, sticky="w")
        ttk.Radiobutton(left, text="Vibration report peak (Hz)", value="vibration", variable=self.snd_source, command=self._snd_source_changed).grid(row=2, column=0, columnspan=2, sticky="w")
        ttk.Radiobutton(left, text="Fingerprint report × scan velocity", value="fingerprint", variable=self.snd_source, command=self._snd_source_changed).grid(row=3, column=0, columnspan=2, sticky="w")
        self.snd_freq_entry = self._field(left, 4, "Frequency (Hz)", self.snd_freq)
        self.snd_scan_entry = self._field(left, 5, "Scan velocity (mm/s)", self.snd_scan_v)
        ttk.Label(left, textvariable=self.snd_freq_label, foreground="#555555", wraplength=260).grid(row=6, column=0, columnspan=2, sticky="w")

        quick_row = ttk.Frame(left)
        quick_row.grid(row=7, column=0, columnspan=2, sticky="ew", pady=(6, 2))
        ttk.Button(quick_row, text="136.1 Hz (Om)", command=lambda: self._snd_pick_tuning("136.1", "tanpura-drone")).pack(side="left", fill="x", expand=True)
        ttk.Button(quick_row, text="432 Hz", command=lambda: self._snd_pick_tuning("432", "warm-bowl")).pack(side="left", fill="x", expand=True, padx=3)
        ttk.Button(quick_row, text="528 Hz", command=lambda: self._snd_pick_tuning("528", "warm-bowl")).pack(side="left", fill="x", expand=True)
        mic_row = ttk.Frame(left)
        mic_row.grid(row=8, column=0, columnspan=2, sticky="ew", pady=(2, 4))
        ttk.Button(mic_row, text="🎤 PC Mic (3 s)", command=self.snd_measure_voice).pack(side="left", fill="x", expand=True)
        ttk.Button(mic_row, text="📱 Phone Companion (USB)", command=self.snd_phone_mic).pack(side="left", fill="x", expand=True, padx=(4, 0))

        ttk.Label(left, text="Output", style="Header.TLabel").grid(row=9, column=0, columnspan=2, sticky="w", pady=(8, 4))
        self._field(left, 10, "Mode", self.snd_mode, widget="combo", values=["sound", "vibration"])
        self._field(left, 11, "Preset", self.snd_preset, widget="combo", values=PRESETS)
        self._field(left, 12, "Duration (s, ≤60)", self.snd_duration)
        ttk.Label(left, text="Amplitude (max 0.8)").grid(row=13, column=0, sticky="w")
        amp = ttk.Scale(left, from_=0.05, to=0.8, variable=self.snd_amp, orient="horizontal")
        amp.grid(row=13, column=1, sticky="ew")
        self._field(left, 14, "Beat Hz (optional)", self.snd_beat)
        self._field(left, 15, "Breath rate Hz (optional)", self.snd_breath)

        btns = ttk.Frame(left)
        btns.grid(row=16, column=0, columnspan=2, sticky="ew", pady=(12, 4))
        ttk.Button(btns, text="▶ Generate & Play", style="Accent.TButton", command=lambda: self.snd_generate(play=True)).pack(side="left", fill="x", expand=True)
        ttk.Button(btns, text="■ Stop", command=self.stop_audio).pack(side="left", padx=(4, 0))
        ttk.Checkbutton(left, text="Loop playback (until Stop)", variable=self.snd_loop).grid(row=17, column=0, columnspan=2, sticky="w", pady=(0, 4))
        ttk.Button(left, text="Generate only", command=lambda: self.snd_generate(play=False)).grid(row=18, column=0, columnspan=2, sticky="ew")
        ttk.Button(left, text="Save WAV…", command=lambda: self._save_copy(self.synth_wav, "Save WAV", ".wav")).grid(row=19, column=0, columnspan=2, sticky="ew", pady=(4, 0))

        note = ("Safety: peak amplitude capped at 0.8, smooth fade-in/out, "
                "sound 20–20000 Hz, vibration 1–1000 Hz. Binaural needs headphones. "
                "Start at low system volume.")
        ttk.Label(left, text=note, foreground="#8a5a00", wraplength=270).grid(row=20, column=0, columnspan=2, sticky="w", pady=(12, 0))
        left.columnconfigure(1, weight=1)

        self.snd_fig, self.snd_axes, self.snd_canvas = self._figure(right, 2, 1)
        self.snd_axes[0].set_title("Waveform")
        self.snd_axes[1].set_title("Spectrum")
        self.snd_canvas.draw_idle()
        self._snd_source_changed()

    def _snd_pick_tuning(self, freq_hz: str, preferred_preset: str) -> None:
        self.snd_source.set("direct")
        self.snd_freq.set(freq_hz)
        if self.snd_preset.get() == "sine":
            self.snd_preset.set(preferred_preset)
        self._snd_source_changed()
        self.set_status(f"Selected {freq_hz} Hz ({self.snd_preset.get()}) — click Generate & Play")

    def snd_measure_voice(self) -> None:
        import time

        self.stop_audio()
        mic_wav = self.workdir / "voice_sample.wav"
        rec = find_recorder(mic_wav, duration_s=3)
        if rec is None:
            messagebox.showwarning("HBME", "No microphone recorder found (pw-record or arecord).")
            return
        cmd, needs_stop = rec

        def work() -> tuple[float, float, Path]:
            if mic_wav.exists():
                mic_wav.unlink()
            proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
            if needs_stop:
                time.sleep(3.0)
                if proc.poll() is None:
                    proc.terminate()
                    try:
                        proc.wait(timeout=2.0)
                    except subprocess.TimeoutExpired:
                        proc.kill()
            else:
                proc.wait(timeout=6.0)
            if not mic_wav.exists() or mic_wav.stat().st_size < 1000:
                err_txt = proc.stderr.read().decode("utf-8", errors="replace").strip() if proc.stderr else ""
                raise RuntimeError(err_txt or "No microphone audio captured (check mic permissions/input device).")
            data, fs = read_wav(mic_wav)
            f0_hz, conf = estimate_voice_pitch_hz(data, fs)
            return f0_hz, conf, mic_wav

        def done(res: object) -> None:
            assert isinstance(res, tuple)
            f0_hz, conf, path = res
            self.snd_source.set("direct")
            self.snd_freq.set(f"{f0_hz:.1f}")
            if self.snd_preset.get() == "sine":
                self.snd_preset.set("tanpura-drone")
            self._snd_source_changed()
            self._snd_render(path, {"waveform": "voice-sample", "parameters": {"frequency_hz": f0_hz}})
            self.set_status(
                f"Measured voice fundamental: {f0_hz:.1f} Hz (confidence {conf:.2f}) — click Generate & Play"
            )

        self.run_job("Recording voice (hum 'mmm' for 3 s)", work, done)

    def _on_phone_mic_wav(self, wav_path: Path) -> tuple[float, float]:
        data, fs = read_wav(wav_path)
        f0_hz, conf = estimate_voice_pitch_hz(data, fs)

        def apply_ui() -> None:
            self.snd_source.set("direct")
            self.snd_freq.set(f"{f0_hz:.1f}")
            if self.snd_preset.get() == "sine":
                self.snd_preset.set("tanpura-drone")
            self._snd_source_changed()
            self._snd_render(wav_path, {"waveform": "phone-mic", "parameters": {"frequency_hz": f0_hz}})
            self.set_status(
                f"Phone mic measured: {f0_hz:.1f} Hz (confidence {conf:.2f}) — click Generate & Play"
            )

        if self.sync:
            self._last_phone_result = (wav_path, f0_hz, conf)
        else:
            self.root.after(0, apply_ui)
        return f0_hz, conf

    def _on_phone_image(self, img_path: Path) -> dict[str, object]:
        conv_png = self.workdir / f"{img_path.stem}_gray.png"
        out_json = self.workdir / f"{img_path.stem}_report.json"
        det = auto_detect_fp_params(img_path)
        det_roi = det["roi"]  # type: ignore[assignment]
        with Image.open(img_path) as im:
            gray = ImageOps.exif_transpose(im).convert("L")
            if det_roi is not None:
                x0, y0, x1, y1 = det_roi
                gray = gray.crop((x0, y0, x1, y1))
            gray.save(conv_png, format="PNG")
        patch_sz = int(det["patch_size"])
        patch_step = int(det["patch_step"])
        args = [
            "fingerprint", "analyze",
            "--input", str(conv_png),
            "--patch-size", str(patch_sz),
            "--patch-step", str(patch_step),
            "--json", str(out_json),
        ]
        if det["min_freq"] and det["max_freq"]:
            args += ["--min-freq", f"{det['min_freq']:.4g}", "--max-freq", f"{det['max_freq']:.4g}"]
        self.cli(args)
        report = json.loads(out_json.read_text(encoding="utf-8"))
        s = report["summary"]
        q = report.get("quality", {})

        def apply_ui() -> None:
            self.fp_input.set(str(img_path))
            self.fp_roi = det_roi
            self.fp_report_roi = det_roi
            self._fp_detected_width_px = int(det["print_width_px"])
            if det_roi is not None:
                rx0, ry0, rx1, ry1 = det_roi
                self.fp_roi_label.set(f"Auto ROI: ({rx0}, {ry0}) → ({rx1}, {ry1}) [{rx1 - rx0}×{ry1 - ry0} px]")
            else:
                self.fp_roi_label.set("ROI: full image (auto-selected)")
            self.fp_ppi_x.set("")
            self.fp_ppi_y.set("")
            self.fp_patch.set(str(patch_sz))
            self.fp_step.set(str(patch_step))
            self.fp_min_freq.set(f"{det['min_freq']:.4g}" if det["min_freq"] else "")
            self.fp_max_freq.set(f"{det['max_freq']:.4g}" if det["max_freq"] else "")
            self.fp_sim_line = None
            self.fp_report = report
            self.fp_report_path = out_json
            self._fp_render(img_path, report, det_roi)
            self.nb.select(0)
            self.set_status(
                f"Phone photo auto-analyzed: {s['median_ridge_frequency_cycles_per_px']:.4f} cycles/px "
                f"(quality {q.get('grade', '-')}; click 'PPI calc…' for cycles/mm)"
            )

        if self.sync:
            self._last_phone_image_report = report
        else:
            self.root.after(0, apply_ui)

        return {
            "median_cycles_per_px": s["median_ridge_frequency_cycles_per_px"],
            "valid_patch_count": s["valid_patch_count"],
            "patch_count": s["patch_count"],
            "quality_grade": q.get("grade", "-"),
        }

    def _on_phone_accel(self, csv_path: Path, fs: float, frame_count: int) -> dict[str, object]:
        # Choose largest power-of-2 segment length <= frame_count // 2, clamped to [32, 1024].
        seg_len = 32
        while seg_len * 2 <= frame_count // 2 and seg_len * 2 <= 1024:
            seg_len *= 2
        out_json = self.workdir / f"{csv_path.stem}_report.json"
        self.cli([
            "vibration", "analyze",
            "--input", str(csv_path),
            "--sample-rate", f"{fs:.6g}",
            "--units", "m/s2",
            "--channels", "ax,ay,az",
            "--segment-length", str(seg_len),
            "--detrend", "mean",
            "--json", str(out_json),
        ])
        report = json.loads(out_json.read_text(encoding="utf-8"))
        peaks = [float(ch["dominant_frequency_hz"]) for ch in report["channels"]]
        worst_grade = report.get("quality", {}).get("worst_grade", "-")

        def apply_ui() -> None:
            self.vib_input.set(str(csv_path))
            self.vib_fs.set(f"{fs:.6g}")
            self.vib_units.set("m/s2")
            self.vib_channels.set("ax,ay,az")
            self.vib_seg.set(str(seg_len))
            self.vib_detrend.set("mean")
            self.vib_report = report
            self.vib_report_path = out_json
            self._vib_render(report)
            self.nb.select(1)
            self.set_status(
                f"Phone accel analyzed ({frame_count} frames resampled to {fs:.0f} Hz) — "
                f"peaks: {', '.join(f'{p:.2f}' for p in peaks)} Hz"
            )

        if self.sync:
            self._last_phone_accel_report = report
        else:
            self.root.after(0, apply_ui)

        return {
            "peaks_hz": [round(p, 3) for p in peaks],
            "quality_grade": worst_grade,
        }

    def snd_phone_mic(self, port: int = 8765, open_browser: bool = True) -> None:
        if self.phone_server is None:
            self.phone_server = PhoneMicServer(
                self.workdir,
                self._on_phone_mic_wav,
                on_image_received=self._on_phone_image,
                on_accel_received=self._on_phone_accel,
                on_ppg_received=self._on_phone_ppg,
                host="127.0.0.1",
                port=port,
            )
        actual_port = self.phone_server.start()
        info = setup_adb_phone_mic(actual_port, open_browser=open_browser)
        if info["adb_ok"]:
            self.phone_server.set_adb_serial(str(info["serial"]))
            self.set_status(
                f"Phone Companion ready on {info['serial']} ({info['phone_url']}) — Mic / Camera / Accel / Pulse"
            )
        else:
            self.set_status(f"Phone Companion running on {info['phone_url']} ({info['message']})")
            if not self.sync:
                messagebox.showwarning(
                    "HBME — Phone Companion",
                    f"{info['message']}\n\nConnect your Android phone with USB debugging enabled and try again.",
                )

    def _snd_source_changed(self) -> None:
        src = self.snd_source.get()
        self.snd_freq_entry.configure(state="normal" if src == "direct" else "disabled")
        self.snd_scan_entry.configure(state="normal" if src == "fingerprint" else "disabled")
        if src == "vibration":
            if self.vib_report:
                self.snd_freq_label.set(f"Using vibration peak {self.vib_report['channels'][0]['dominant_frequency_hz']:.3f} Hz")
            else:
                self.snd_freq_label.set("Run a vibration analysis first.")
        elif src == "fingerprint":
            s = (self.fp_report or {}).get("summary", {})
            if s.get("physical_scale_available"):
                self.snd_freq_label.set(f"{s['median_ridge_frequency_cycles_per_mm']:.3f} cycles/mm × scan velocity → Hz")
            else:
                self.snd_freq_label.set("Needs a fingerprint analysis with known PPI.")
        else:
            self.snd_freq_label.set("")

    def snd_generate(self, play: bool, on_complete: Callable[[dict], None] | None = None) -> None:
        self.stop_audio()
        src = self.snd_source.get()
        mode = self.snd_mode.get()
        preset = self.snd_preset.get()
        wav = self.workdir / f"hbme_{mode}_{preset}.wav"
        rep = self.workdir / f"hbme_{mode}_{preset}.json"
        args = ["synth", mode]
        if src == "direct":
            args += ["--freq-hz", self.snd_freq.get().strip()]
        elif src == "vibration":
            if not self.vib_report_path:
                messagebox.showwarning("HBME", "Run a vibration analysis first.")
                return
            args += ["--from-vib-report", str(self.vib_report_path)]
        else:
            if not self.fp_report_path or not self.fp_report:
                messagebox.showwarning("HBME", "Run a fingerprint analysis first.")
                return
            if not self.fp_report.get("summary", {}).get("physical_scale_available"):
                messagebox.showwarning(
                    "HBME — PPI Required",
                    "This fingerprint report has unknown physical scale (no cycles/mm).\n\n"
                    "To map ridge frequency to Hz:\n"
                    "1. On the Fingerprint tab, enter PPI X and PPI Y (or click 'PPI calc…').\n"
                    "2. Click Analyze.\n"
                    "3. Return here and click Generate & Play.",
                )
                self.nb.select(0)
                return
            args += ["--from-fp-report", str(self.fp_report_path), "--scan-velocity-mm-s", self.snd_scan_v.get().strip()]

        if preset in AMBIENT:
            args += ["--preset", preset]
        else:
            args += ["--waveform", preset]
        args += ["--duration", self.snd_duration.get().strip(),
                 "--amplitude", f"{min(0.8, max(0.05, self.snd_amp.get())):.3f}",
                 "--wav", str(wav), "--json", str(rep)]
        if self.snd_beat.get().strip():
            args += ["--beat-hz", self.snd_beat.get().strip()]
        if self.snd_breath.get().strip():
            args += ["--breath-rate", self.snd_breath.get().strip()]

        def work() -> dict:
            self.cli(args)
            return json.loads(rep.read_text(encoding="utf-8"))

        def done(report: object) -> None:
            assert isinstance(report, dict)
            self.synth_wav, self.synth_report = wav, report
            self._snd_render(wav, report)
            p = report["parameters"]
            self.set_status(f"Generated {p['frequency_hz']:.2f} Hz {report['waveform']} "
                            f"({p['channel_count']} ch, {p['duration_s']:.1f} s) → {wav}")
            if play:
                self.play_audio(wav)
            if on_complete is not None:
                on_complete(report)

        self.run_job("Synthesizing", work, done)

    def _snd_render(self, wav: Path, rep: dict) -> None:
        data, fs = read_wav(wav)
        ax_w, ax_s = self.snd_axes
        ax_w.clear()
        ax_s.clear()
        t = np.arange(data.shape[0]) / fs
        f0 = rep["parameters"]["frequency_hz"]
        mid = data.shape[0] // 2
        span = int(min(data.shape[0] // 2, max(fs * 6.0 / f0, fs * 0.02)))
        sl = slice(max(0, mid - span // 2), mid + span // 2)
        names = ["L", "R"] if data.shape[1] == 2 else ["mono"]
        for c in range(data.shape[1]):
            ax_w.plot(t[sl] * 1000.0, data[sl, c], lw=1.0, label=names[c])
        ax_w.set_title(f"Waveform (zoom, {rep['waveform']}, {f0:.2f} Hz)")
        ax_w.set_xlabel("Time (ms)")
        ax_w.set_ylabel("Amplitude")
        ax_w.set_ylim(-0.85, 0.85)
        ax_w.grid(alpha=0.3)
        ax_w.legend(loc="upper right")

        mono = data.mean(axis=1)
        spec = np.abs(np.fft.rfft(mono * np.hanning(mono.size)))
        freqs = np.fft.rfftfreq(mono.size, 1.0 / fs)
        spec_db = 20.0 * np.log10(np.maximum(spec / max(spec.max(), 1e-12), 1e-6))
        ax_s.plot(freqs, spec_db, lw=0.9, color="#2ca02c")
        ax_s.set_xlim(0, min(fs / 2, max(4.0 * f0, 200.0)))
        ax_s.set_ylim(-90, 3)
        ax_s.set_title("Spectrum")
        ax_s.set_xlabel("Frequency (Hz)")
        ax_s.set_ylabel("dB (relative)")
        ax_s.grid(alpha=0.3)
        self.snd_canvas.draw_idle()

    def play_audio(self, wav: Path) -> None:
        self.stop_audio()
        want_loop = bool(self.snd_loop.get())

        if want_loop:
            try:
                data, fs = read_wav(wav)
            except Exception as exc:  # noqa: BLE001
                messagebox.showerror("HBME", f"Failed to read WAV for looping: {exc}")
                return
            fs_int = int(round(fs))
            ch = int(data.shape[1])
            raw_cmd = find_raw_stream_cmd(fs_int, ch)
            if raw_cmd is not None:
                params = (self.synth_report or {}).get("parameters", {})
                fade_ms = float(params.get("fade_ms", 25.0))
                f0_hz = float(params.get("frequency_hz", 0.0)) or None
                intro_pcm, loop_pcm = build_seamless_loop(data, fs, fade_ms=fade_ms, f0_hz=f0_hz)
                stop_ev = threading.Event()
                self._stop_event = stop_ev
                self.looping = True
                proc = subprocess.Popen(
                    raw_cmd,
                    stdin=subprocess.PIPE,
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                )
                self.player_proc = proc
                chunk_bytes = 4096 * 2 * ch

                def stream_worker() -> None:
                    pipe = proc.stdin
                    if pipe is None:
                        return
                    try:
                        for offset in range(0, len(intro_pcm), chunk_bytes):
                            if stop_ev.is_set():
                                return
                            pipe.write(intro_pcm[offset : offset + chunk_bytes])
                            pipe.flush()
                        loop_len = len(loop_pcm)
                        while not stop_ev.is_set():
                            for offset in range(0, loop_len, chunk_bytes):
                                if stop_ev.is_set():
                                    return
                                pipe.write(loop_pcm[offset : offset + chunk_bytes])
                                pipe.flush()
                    except (BrokenPipeError, OSError, ValueError):
                        return
                    finally:
                        try:
                            pipe.close()
                        except Exception:  # noqa: BLE001
                            pass

                self._stream_thread = threading.Thread(target=stream_worker, daemon=True)
                self._stream_thread.start()
                self.set_status(f"Looping seamlessly: {wav.name} via {raw_cmd[0]} (click Stop to end)")
                return

        if not self.player_cmd:
            messagebox.showinfo("HBME", f"No audio player found (pw-play/paplay/aplay/ffplay).\nWAV saved at {wav}")
            return
        self.looping = False
        self.player_proc = subprocess.Popen([*self.player_cmd, str(wav)],
                                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.set_status(f"Playing {wav.name} via {self.player_cmd[0]}")

    def stop_audio(self) -> None:
        was_active = self.looping or (self.player_proc is not None and self.player_proc.poll() is None)
        self.looping = False
        self._stop_event.set()
        proc = self.player_proc
        self.player_proc = None
        if proc is not None:
            if proc.stdin is not None:
                try:
                    proc.stdin.close()
                except Exception:  # noqa: BLE001
                    pass
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=1.0)
                except subprocess.TimeoutExpired:
                    proc.kill()
        thr = self._stream_thread
        self._stream_thread = None
        if thr is not None and thr.is_alive():
            thr.join(timeout=1.0)
        if was_active:
            self.set_status("Playback stopped")

    # ------------------------------------------------------- experiments tab
    def _build_experiments_tab(self, nb: ttk.Notebook) -> None:
        tab = ttk.Frame(nb)
        nb.add(tab, text="  Experiments  ")
        left = ttk.Frame(tab, padding=10)
        left.pack(side="left", fill="y")
        right = ttk.Frame(tab, padding=(0, 10, 10, 10))
        right.pack(side="left", fill="both", expand=True)

        inner = ttk.Notebook(left)
        inner.pack(fill="both", expand=True)

        # Sub-tab 1: Repeatability
        rep_frm = ttk.Frame(inner, padding=8)
        inner.add(rep_frm, text="Repeatability")
        self.exp_rep_metric = tk.StringVar(value="fp_freq_mm")
        self._field(rep_frm, 0, "Metric", self.exp_rep_metric, widget="combo",
                    values=["fp_freq_mm", "fp_freq_px", "vib_peak_hz", "vib_rms"])
        ttk.Label(rep_frm, text="Report JSON files (≥ 2):").grid(row=1, column=0, columnspan=2, sticky="w", pady=(6, 2))
        self.exp_rep_list = tk.Listbox(rep_frm, width=38, height=7, exportselection=False)
        self.exp_rep_list.grid(row=2, column=0, columnspan=2, sticky="ew")
        r_btns1 = ttk.Frame(rep_frm)
        r_btns1.grid(row=3, column=0, columnspan=2, sticky="ew", pady=(4, 2))
        ttk.Button(r_btns1, text="+ Current FP", command=lambda: self._exp_add_snapshot("rep", "fp")).pack(side="left", fill="x", expand=True)
        ttk.Button(r_btns1, text="+ Current Vib", command=lambda: self._exp_add_snapshot("rep", "vib")).pack(side="left", fill="x", expand=True, padx=(3, 0))
        r_btns2 = ttk.Frame(rep_frm)
        r_btns2.grid(row=4, column=0, columnspan=2, sticky="ew", pady=(0, 2))
        ttk.Button(r_btns2, text="Add JSON…", command=lambda: self._exp_browse_json("rep")).pack(side="left", fill="x", expand=True)
        ttk.Button(r_btns2, text="Remove", command=lambda: self._exp_remove_selected("rep")).pack(side="left", padx=3)
        ttk.Button(r_btns2, text="Clear", command=lambda: self._exp_clear("rep")).pack(side="left")
        ttk.Button(rep_frm, text="Load Demo (3)", command=self._exp_load_demo_repeatability).grid(row=5, column=0, columnspan=2, sticky="ew", pady=(2, 4))
        ttk.Button(rep_frm, text="Run Repeatability", style="Accent.TButton", command=self.exp_run_repeatability).grid(row=6, column=0, columnspan=2, sticky="ew")
        ttk.Button(rep_frm, text="Save JSON…", command=lambda: self._save_copy(self.exp_rep_report_path, "Save repeatability report", ".json")).grid(row=7, column=0, columnspan=2, sticky="ew", pady=(4, 0))
        self.exp_rep_summary = tk.Text(rep_frm, width=38, height=11, wrap="word", relief="flat", background="#f6f6f6")
        self.exp_rep_summary.grid(row=8, column=0, columnspan=2, sticky="nsew", pady=(8, 0))
        rep_frm.columnconfigure(1, weight=1)

        # Sub-tab 2: Cross-Modal Compare
        cmp_frm = ttk.Frame(inner, padding=8)
        inner.add(cmp_frm, text="Cross-Modal Compare")
        self.exp_x_metric = tk.StringVar(value="fp_freq_mm")
        self.exp_y_metric = tk.StringVar(value="vib_peak_hz")
        self._field(cmp_frm, 0, "X metric (FP)", self.exp_x_metric, widget="combo", values=["fp_freq_mm", "fp_freq_px"])
        self.exp_x_list = tk.Listbox(cmp_frm, width=38, height=4, exportselection=False)
        self.exp_x_list.grid(row=1, column=0, columnspan=2, sticky="ew", pady=(2, 2))
        xb = ttk.Frame(cmp_frm)
        xb.grid(row=2, column=0, columnspan=2, sticky="ew")
        ttk.Button(xb, text="+ Current FP", command=lambda: self._exp_add_snapshot("x", "fp")).pack(side="left", fill="x", expand=True)
        ttk.Button(xb, text="Add…", command=lambda: self._exp_browse_json("x")).pack(side="left", padx=3)
        ttk.Button(xb, text="Clear", command=lambda: self._exp_clear("x")).pack(side="left")

        self._field(cmp_frm, 3, "Y metric (Vib)", self.exp_y_metric, widget="combo", values=["vib_peak_hz", "vib_rms"])
        self.exp_y_list = tk.Listbox(cmp_frm, width=38, height=4, exportselection=False)
        self.exp_y_list.grid(row=4, column=0, columnspan=2, sticky="ew", pady=(2, 2))
        yb = ttk.Frame(cmp_frm)
        yb.grid(row=5, column=0, columnspan=2, sticky="ew")
        ttk.Button(yb, text="+ Current Vib", command=lambda: self._exp_add_snapshot("y", "vib")).pack(side="left", fill="x", expand=True)
        ttk.Button(yb, text="Add…", command=lambda: self._exp_browse_json("y")).pack(side="left", padx=3)
        ttk.Button(yb, text="Clear", command=lambda: self._exp_clear("y")).pack(side="left")

        ttk.Button(cmp_frm, text="Load Demo Pairs (3)", command=self._exp_load_demo_compare).grid(row=6, column=0, columnspan=2, sticky="ew", pady=(6, 4))
        ttk.Button(cmp_frm, text="Run Comparison", style="Accent.TButton", command=self.exp_run_compare).grid(row=7, column=0, columnspan=2, sticky="ew")
        ttk.Button(cmp_frm, text="Save JSON…", command=lambda: self._save_copy(self.exp_cmp_report_path, "Save cross-modal report", ".json")).grid(row=8, column=0, columnspan=2, sticky="ew", pady=(4, 0))
        self.exp_cmp_summary = tk.Text(cmp_frm, width=38, height=10, wrap="word", relief="flat", background="#f6f6f6")
        self.exp_cmp_summary.grid(row=9, column=0, columnspan=2, sticky="nsew", pady=(6, 0))
        cmp_frm.columnconfigure(1, weight=1)

        self.exp_fig, self.exp_axes, self.exp_canvas = self._figure(right, 1, 2)
        self.exp_axes[0].set_title("Experiments — run repeatability or compare")
        self.exp_axes[1].set_title("Distribution / Rank comparison")
        self.exp_canvas.draw_idle()

    def _exp_target(self, which: str) -> tuple[list[Path], tk.Listbox]:
        if which == "rep":
            return self.exp_rep_paths, self.exp_rep_list
        if which == "x":
            return self.exp_x_paths, self.exp_x_list
        return self.exp_y_paths, self.exp_y_list

    def _exp_append_path(self, which: str, path: Path) -> None:
        paths, lb = self._exp_target(which)
        paths.append(path)
        lb.insert("end", path.name)

    def _exp_add_snapshot(self, which: str, kind: str) -> None:
        src = self.fp_report_path if kind == "fp" else self.vib_report_path
        if src is None or not src.is_file():
            label = "fingerprint" if kind == "fp" else "vibration"
            messagebox.showinfo("HBME", f"Run a {label} analysis first.")
            return
        self._exp_snap_id += 1
        snap = self.workdir / f"exp_{kind}_{self._exp_snap_id}.json"
        shutil.copyfile(src, snap)
        self._exp_append_path(which, snap)
        self.set_status(f"Added snapshot {snap.name} to Experiments")

    def _exp_browse_json(self, which: str) -> None:
        selected = filedialog.askopenfilenames(
            title="Select HBME JSON report(s)",
            initialdir=str(self.workdir),
            filetypes=[("JSON reports", "*.json"), ("All files", "*")],
        )
        for p in selected:
            self._exp_append_path(which, Path(p))

    def _exp_remove_selected(self, which: str) -> None:
        paths, lb = self._exp_target(which)
        sel = list(lb.curselection())
        for idx in reversed(sel):
            lb.delete(idx)
            del paths[idx]

    def _exp_clear(self, which: str) -> None:
        paths, lb = self._exp_target(which)
        paths.clear()
        lb.delete(0, "end")

    def _exp_extract_metric_py(self, json_path: Path, metric: str) -> float:
        rep = json.loads(json_path.read_text(encoding="utf-8"))
        if metric == "fp_freq_mm":
            return float(rep["summary"]["median_ridge_frequency_cycles_per_mm"])
        if metric == "fp_freq_px":
            return float(rep["summary"]["median_ridge_frequency_cycles_per_px"])
        if metric == "vib_peak_hz":
            return float(rep["channels"][0]["dominant_frequency_hz"])
        if metric == "vib_rms":
            return float(rep["channels"][0]["rms_acceleration_m_s2"])
        raise ValueError(f"Unsupported metric: {metric}")

    def _exp_generate_demo_fp(self) -> list[Path]:
        names = [
            "fp_grating_0deg_500ppi.png",
            "fp_grating_37deg_500ppi.png",
            "fp_grating_90deg_500ppi.png",
        ]
        out_paths: list[Path] = []
        for idx, name in enumerate(names, 1):
            src = FIXTURES / name
            if not src.is_file():
                raise FileNotFoundError(f"Missing fixture: {src}")
            dst = self.workdir / f"demo_fp_{idx}.json"
            self.cli([
                "fingerprint", "analyze",
                "--input", str(src),
                "--ppi-x", "500", "--ppi-y", "500",
                "--json", str(dst),
            ])
            out_paths.append(dst)
        return out_paths

    def _exp_generate_demo_vib(self) -> list[Path]:
        src = FIXTURES / "vib_3axis_m_s2.csv"
        if not src.is_file():
            raise FileNotFoundError(f"Missing fixture: {src}")
        out_paths: list[Path] = []
        for idx, ch in enumerate(["ax", "ay", "az"], 1):
            dst = self.workdir / f"demo_vib_{idx}_{ch}.json"
            self.cli([
                "vibration", "analyze",
                "--input", str(src),
                "--sample-rate", "1000", "--units", "m/s2",
                "--channels", ch, "--segment-length", "1024",
                "--json", str(dst),
            ])
            out_paths.append(dst)
        return out_paths

    def _exp_load_demo_repeatability(self) -> None:
        def work() -> list[Path]:
            return self._exp_generate_demo_fp()

        def done(res: object) -> None:
            assert isinstance(res, list)
            self._exp_clear("rep")
            self.exp_rep_metric.set("fp_freq_mm")
            for p in res:
                self._exp_append_path("rep", p)
            self.exp_run_repeatability()

        self.run_job("Generating demo FP reports", work, done)

    def _exp_load_demo_compare(self) -> None:
        def work() -> tuple[list[Path], list[Path]]:
            return self._exp_generate_demo_fp(), self._exp_generate_demo_vib()

        def done(res: object) -> None:
            assert isinstance(res, tuple)
            fps, vibs = res
            self._exp_clear("x")
            self._exp_clear("y")
            self.exp_x_metric.set("fp_freq_mm")
            self.exp_y_metric.set("vib_peak_hz")
            for p in fps:
                self._exp_append_path("x", p)
            for p in vibs:
                self._exp_append_path("y", p)
            self.exp_run_compare()

        self.run_job("Generating demo cross-modal pairs", work, done)

    def exp_run_repeatability(self) -> None:
        if len(self.exp_rep_paths) < 2:
            if self.sync:
                raise ValueError("Add at least 2 report JSON files for repeatability.")
            messagebox.showwarning("HBME", "Add at least 2 report JSON files first (or click 'Load Demo (3)').")
            return
        metric = self.exp_rep_metric.get()
        paths = list(self.exp_rep_paths)
        out = self.workdir / "repeatability_report.json"

        def work() -> tuple[dict, list[float]]:
            self.cli([
                "experiment", "repeatability",
                "--metric", metric,
                "--inputs", ",".join(str(p) for p in paths),
                "--json", str(out),
            ])
            rep = json.loads(out.read_text(encoding="utf-8"))
            vals = [self._exp_extract_metric_py(p, metric) for p in paths]
            return rep, vals

        def done(res: object) -> None:
            assert isinstance(res, tuple)
            rep, vals = res
            self.exp_rep_report, self.exp_rep_report_path = rep, out
            self._exp_render_repeatability(rep, vals)
            self.set_status(f"Repeatability complete ({rep['count']} runs, {rep['unit']})")

        self.run_job("Computing repeatability", work, done)

    def _exp_render_repeatability(self, rep: dict, vals: list[float]) -> None:
        cv = rep.get("cv_percent")
        cv_str = "N/A (mean ≈ 0)" if cv is None else f"{cv:.2f} %"
        unit = rep["unit"]
        lines = [
            f"Metric: {rep['metric']} ({unit})",
            f"Count:  {rep['count']}",
            f"Mean:   {rep['mean']:.6g} {unit}",
            f"SD:     {rep['sd']:.6g} {unit}",
            f"CV:     {cv_str}",
            f"Median: {rep['median']:.6g} {unit}",
            f"IQR:    {rep['iqr']:.6g} {unit}",
            f"Range:  [{rep['min']:.6g}, {rep['max']:.6g}] {unit}",
        ]
        self.exp_rep_summary.delete("1.0", "end")
        self.exp_rep_summary.insert("1.0", "\n".join(lines))

        ax1, ax2 = self.exp_axes
        ax1.clear()
        ax2.clear()
        xs = np.arange(1, len(vals) + 1)
        ax1.plot(xs, vals, marker="o", ms=7, lw=1.5, color="#1f77b4", label="Runs")
        mean = float(rep["mean"])
        sd = float(rep["sd"])
        ax1.axhline(mean, color="#d62728", ls="-", lw=1.2, label=f"Mean ({mean:.4g})")
        ax1.axhspan(mean - sd, mean + sd, color="#d62728", alpha=0.14, label=f"±1 SD ({sd:.3g})")
        ax1.set_xticks(xs)
        ax1.set_title(f"Repeatability: {rep['metric']}")
        ax1.set_xlabel("Run #")
        ax1.set_ylabel(unit)
        ax1.grid(True, alpha=0.3)
        ax1.legend()

        ax2.boxplot(vals, vert=True, widths=0.4)
        ax2.scatter(np.ones(len(vals)), vals, color="#ff7f0e", zorder=4, s=40)
        ax2.set_title(f"Distribution (IQR = {rep['iqr']:.4g} {unit})")
        ax2.set_ylabel(unit)
        ax2.set_xticks([1])
        ax2.set_xticklabels([rep["metric"]])
        ax2.grid(True, axis="y", alpha=0.3)
        self.exp_canvas.draw_idle()

    def exp_run_compare(self) -> None:
        if len(self.exp_x_paths) < 3 or len(self.exp_x_paths) != len(self.exp_y_paths):
            msg = "Provide equal-length X and Y report lists (≥ 3 pairs each)."
            if self.sync:
                raise ValueError(msg)
            messagebox.showwarning("HBME", f"{msg}\n\nTip: click 'Load Demo Pairs (3)'.")
            return
        xm = self.exp_x_metric.get()
        ym = self.exp_y_metric.get()
        xp = list(self.exp_x_paths)
        yp = list(self.exp_y_paths)
        out = self.workdir / "crossmodal_report.json"

        def work() -> tuple[dict, list[float], list[float]]:
            self.cli([
                "experiment", "compare",
                "--x-reports", ",".join(str(p) for p in xp), "--x-metric", xm,
                "--y-reports", ",".join(str(p) for p in yp), "--y-metric", ym,
                "--json", str(out),
            ])
            rep = json.loads(out.read_text(encoding="utf-8"))
            xv = [self._exp_extract_metric_py(p, xm) for p in xp]
            yv = [self._exp_extract_metric_py(p, ym) for p in yp]
            return rep, xv, yv

        def done(res: object) -> None:
            assert isinstance(res, tuple)
            rep, xv, yv = res
            self.exp_cmp_report, self.exp_cmp_report_path = rep, out
            self._exp_render_compare(rep, xv, yv)
            self.set_status(
                f"Cross-modal compare complete (n={rep['pair_count']}, r={rep['pearson_r']:.3f}, ρ={rep['spearman_rho']:.3f})"
            )

        self.run_job("Comparing modalities", work, done)

    @staticmethod
    def _rank_average_ties(vals: list[float]) -> np.ndarray:
        arr = np.asarray(vals, dtype=np.float64)
        order = np.argsort(arr, kind="mergesort")
        ranks = np.empty(arr.size, dtype=np.float64)
        i = 0
        while i < arr.size:
            j = i
            while j + 1 < arr.size and arr[order[j + 1]] == arr[order[i]]:
                j += 1
            r = 0.5 * (float(i) + float(j)) + 1.0
            ranks[order[i : j + 1]] = r
            i = j + 1
        return ranks

    def _exp_render_compare(self, rep: dict, xv: list[float], yv: list[float]) -> None:
        rx = rep["x"]
        ry = rep["y"]
        lines = [
            f"Pairs (n): {rep['pair_count']}",
            f"X: {rx['label']} = {rx['mean']:.4g} ± {rx['sd']:.3g} {rx['unit']}",
            f"Y: {ry['label']} = {ry['mean']:.4g} ± {ry['sd']:.3g} {ry['unit']}",
            f"Pearson r:    {rep['pearson_r']:.4f}",
            f"Spearman rho: {rep['spearman_rho']:.4f}",
            "",
            "EXPLORATORY ONLY — NO CAUSATION IMPLIED.",
        ]
        if rep.get("underpowered_warning"):
            lines.append("UNDERPOWERED WARNING: n < 20 pairs.")
        self.exp_cmp_summary.delete("1.0", "end")
        self.exp_cmp_summary.insert("1.0", "\n".join(lines))

        ax1, ax2 = self.exp_axes
        ax1.clear()
        ax2.clear()
        ax1.scatter(xv, yv, s=55, color="#1f77b4", edgecolor="white", zorder=4)
        ax1.set_title(f"Exploratory scatter (r = {rep['pearson_r']:.3f}, n = {rep['pair_count']})")
        ax1.set_xlabel(f"{rx['label']} ({rx['unit']})")
        ax1.set_ylabel(f"{ry['label']} ({ry['unit']})")
        ax1.grid(True, alpha=0.3)

        xr = self._rank_average_ties(xv)
        yr = self._rank_average_ties(yv)
        ax2.scatter(xr, yr, s=55, color="#2ca02c", edgecolor="white", zorder=4)
        ax2.set_title(f"Rank scatter (Spearman ρ = {rep['spearman_rho']:.3f})")
        ax2.set_xlabel(f"Rank of {rx['label']}")
        ax2.set_ylabel(f"Rank of {ry['label']}")
        ax2.grid(True, alpha=0.3)
        self.exp_canvas.draw_idle()

    # --------------------------------------------------------- pulse / hrv tab
    def _build_ppg_tab(self, nb: ttk.Notebook) -> None:
        tab = ttk.Frame(nb)
        nb.add(tab, text="  Pulse / HRV  ")
        left = ttk.Frame(tab, padding=10)
        left.pack(side="left", fill="y")
        right = ttk.Frame(tab, padding=(0, 10, 10, 10))
        right.pack(side="left", fill="both", expand=True)

        ttk.Label(left, text="Heart Rate Variability & Resonance", style="Header.TLabel").grid(
            row=0, column=0, columnspan=2, sticky="w", pady=(0, 6))
        ttk.Button(left, text="📱 Measure Pulse on Samsung Phone", style="Accent.TButton",
                   command=self.snd_phone_mic).grid(row=1, column=0, columnspan=2, sticky="ew", pady=(0, 3))
        ttk.Button(left, text="Load RR-Interval CSV…", command=self._ppg_load_rr_csv).grid(
            row=2, column=0, columnspan=2, sticky="ew", pady=(0, 6))

        ttk.Label(left, text="Guided breathing pacer", style="Header.TLabel").grid(
            row=3, column=0, columnspan=2, sticky="w", pady=(4, 2))
        self.ppg_pacer_bpm = tk.StringVar(value="5.5")
        self._field(left, 4, "Target rate (bpm)", self.ppg_pacer_bpm, widget="combo",
                    values=["6.5", "6.0", "5.5", "5.0", "4.5"], width=8)
        self.ppg_pacer_canvas = tk.Canvas(left, width=240, height=74, bg="#10151c", highlightthickness=0)
        self.ppg_pacer_canvas.grid(row=5, column=0, columnspan=2, pady=(4, 3))
        self._ppg_pacer_oval = self.ppg_pacer_canvas.create_oval(95, 12, 145, 62, fill="#1f8f7a", outline="#5ef2c4", width=2)
        self._ppg_pacer_text = self.ppg_pacer_canvas.create_text(120, 37, text="Ready", fill="#eef3f7", font=("TkDefaultFont", 9, "bold"))
        self.ppg_pacer_btn = ttk.Button(left, text="▶ Start Pacer", command=self._ppg_toggle_pacer)
        self.ppg_pacer_btn.grid(row=6, column=0, columnspan=2, sticky="ew", pady=(0, 6))

        ttk.Label(left, text="Resonance trials:", style="Header.TLabel").grid(
            row=7, column=0, columnspan=2, sticky="w", pady=(2, 2))
        self.ppg_trials_list = tk.Listbox(left, width=38, height=5, exportselection=False)
        self.ppg_trials_list.grid(row=8, column=0, columnspan=2, sticky="ew")
        tb = ttk.Frame(left)
        tb.grid(row=9, column=0, columnspan=2, sticky="ew", pady=(3, 3))
        ttk.Button(tb, text="Clear Trials", command=self._ppg_clear_trials).pack(side="left", fill="x", expand=True)
        ttk.Button(tb, text="Save JSON…", command=lambda: self._save_copy(self.ppg_report_path, "Save PPG/HRV report", ".json")).pack(side="left", fill="x", expand=True, padx=(4, 0))
        ttk.Button(left, text="🔊 Sync Sound Tab to Resonance Rate", command=self._ppg_sync_to_sound).grid(
            row=10, column=0, columnspan=2, sticky="ew", pady=(0, 6))

        self.ppg_summary = tk.Text(left, width=38, height=13, wrap="word", relief="flat", background="#f6f6f6")
        self.ppg_summary.grid(row=11, column=0, columnspan=2, sticky="nsew")
        self.ppg_summary.insert("1.0", f"Open Phone Companion on your Samsung phone and select the Pulse tab.\n\n{PPG_DISCLAIMER}")
        left.columnconfigure(1, weight=1)

        self.ppg_fig, self.ppg_axes, self.ppg_canvas = self._figure(right, 3, 1)
        self.ppg_axes[0].set_title("PPG Pulse Waveform (last 15 s)")
        self.ppg_axes[1].set_title("Instantaneous Heart Rate (RSA tachogram)")
        self.ppg_axes[2].set_title("HRV Power Spectral Density (resonance band 0.07–0.12 Hz)")
        self.ppg_canvas.draw_idle()

    def _ppg_toggle_pacer(self) -> None:
        if self._pacer_active:
            self._ppg_stop_pacer()
            return
        import time

        self._pacer_active = True
        self._pacer_t0 = time.monotonic()
        self.ppg_pacer_btn.configure(text="■ Stop Pacer")
        self._ppg_pacer_tick()

    def _ppg_pacer_tick(self) -> None:
        if not self._pacer_active:
            return
        import time

        try:
            bpm = float(self.ppg_pacer_bpm.get())
        except ValueError:
            bpm = 5.5
        t = time.monotonic() - self._pacer_t0
        phase = 2.0 * np.pi * (bpm / 60.0) * t
        swell = 0.5 * (1.0 - float(np.cos(phase)))
        r = 16.0 + 18.0 * swell
        cx, cy = 120.0, 37.0
        self.ppg_pacer_canvas.coords(self._ppg_pacer_oval, cx - r, cy - r, cx + r, cy + r)
        label = "Inhale" if float(np.sin(phase)) >= 0.0 else "Exhale"
        self.ppg_pacer_canvas.itemconfigure(self._ppg_pacer_text, text=label)
        self._pacer_after_id = self.root.after(60, self._ppg_pacer_tick)

    def _ppg_stop_pacer(self) -> None:
        self._pacer_active = False
        if self._pacer_after_id is not None:
            try:
                self.root.after_cancel(self._pacer_after_id)
            except Exception:  # noqa: BLE001
                pass
            self._pacer_after_id = None
        if hasattr(self, "ppg_pacer_btn"):
            self.ppg_pacer_btn.configure(text="▶ Start Pacer")
            self.ppg_pacer_canvas.coords(self._ppg_pacer_oval, 95, 12, 145, 62)
            self.ppg_pacer_canvas.itemconfigure(self._ppg_pacer_text, text="Ready")

    def _ppg_clear_trials(self) -> None:
        self.ppg_trials.clear()
        self.ppg_trials_list.delete(0, "end")
        self.set_status("Cleared HRV resonance trials")

    def _ppg_record_report(self, rep: dict, out_path: Path) -> None:
        self.ppg_report = rep
        self.ppg_report_path = out_path
        self.ppg_trials.append(rep)
        bpm = rep.get("breath_rate_bpm")
        bpm_txt = f"{bpm:.1f} bpm" if bpm else "free"
        self.ppg_trials_list.insert(
            "end",
            f"#{len(self.ppg_trials)} [{bpm_txt}] HR {rep['mean_hr_bpm']:.1f} · "
            f"Res {rep['resonance_band_power_ms2']:.0f} · {rep['quality_grade']}",
        )
        self._ppg_render(rep)

    def _on_phone_ppg(self, payload: dict[str, object]) -> dict[str, object]:
        samples = payload.get("samples")
        raw_bpm = payload.get("breath_rate_bpm")
        bpm_val = float(raw_bpm) if raw_bpm not in (None, "", 0, "0") else None
        if samples is None:
            raise ValueError("Missing 'samples' array in /upload-ppg payload.")
        rep = analyze_ppg_samples(samples, breath_rate_bpm=bpm_val)  # type: ignore[arg-type]
        self._ppg_counter += 1
        out_json = self.workdir / f"phone_ppg_{self._ppg_counter}.json"
        out_json.write_text(json.dumps(rep, indent=2), encoding="utf-8")

        def apply_ui() -> None:
            self._ppg_record_report(rep, out_json)
            self.nb.select(4)
            self.set_status(
                f"Phone PPG analyzed: HR {rep['mean_hr_bpm']:.1f} bpm, "
                f"RMSSD {rep['rmssd_ms']:.0f} ms, peak {rep['peak_hrv_freq_hz']:.3f} Hz ({rep['quality_grade']})"
            )

        if self.sync:
            self._last_phone_ppg_report = rep
            self.ppg_report = rep
            self.ppg_report_path = out_json
        else:
            self.root.after(0, apply_ui)

        return {
            "mean_hr_bpm": rep["mean_hr_bpm"],
            "rmssd_ms": rep["rmssd_ms"],
            "peak_hrv_freq_hz": rep["peak_hrv_freq_hz"],
            "peak_hrv_bpm": rep["peak_hrv_bpm"],
            "resonance_coherence": rep["resonance_coherence"],
            "quality_grade": rep["quality_grade"],
        }

    def _ppg_load_rr_csv(self) -> None:
        path = filedialog.askopenfilename(
            title="Select RR-interval CSV",
            filetypes=[("CSV", "*.csv"), ("All files", "*")],
        )
        if not path:
            return
        try:
            bpm = float(self.ppg_pacer_bpm.get())
        except ValueError:
            bpm = None

        def work() -> tuple[dict, Path]:
            rep = analyze_rr_intervals_csv(Path(path), breath_rate_bpm=bpm)
            self._ppg_counter += 1
            out_json = self.workdir / f"rr_hrv_{self._ppg_counter}.json"
            out_json.write_text(json.dumps(rep, indent=2), encoding="utf-8")
            return rep, out_json

        def done(res: object) -> None:
            assert isinstance(res, tuple)
            rep, out_json = res
            self._ppg_record_report(rep, out_json)
            self.set_status(f"Loaded RR-interval CSV: HR {rep['mean_hr_bpm']:.1f} bpm, RMSSD {rep['rmssd_ms']:.0f} ms")

        self.run_job("Analyzing RR-interval CSV", work, done)

    def _ppg_render(self, rep: dict) -> None:
        best = select_best_resonance_trial(self.ppg_trials)
        bpm_str = f"{rep['breath_rate_bpm']:.1f} bpm ({rep['breath_rate_bpm']/60.0:.4f} Hz)" if rep.get("breath_rate_bpm") else "Free"
        lines = [
            f"Quality:   {rep['quality_grade']} (SNR {rep['cardiac_snr']:.1f}, artifacts {100*rep['artifact_fraction']:.1f}%)",
            f"Breathing: {bpm_str}",
            f"Duration:  {rep['duration_s']:.1f} s ({rep['clean_intervals']} clean beats)",
            f"Heart rate: {rep['mean_hr_bpm']:.1f} bpm (RR {rep['mean_rr_ms']:.0f} ms)",
            f"RMSSD:     {rep['rmssd_ms']:.1f} ms   SDNN: {rep['sdnn_ms']:.1f} ms",
            f"RSA swing: {rep['rsa_amplitude_bpm']:.1f} bpm (p10–p90)",
            f"HRV peak:  {rep['peak_hrv_freq_hz']:.4f} Hz ({rep['peak_hrv_bpm']:.1f} bpm)",
            f"LF / HF:   {rep['lf_power_ms2']:.0f} / {rep['hf_power_ms2']:.0f} ms²",
            f"Res. coh:  {rep['resonance_coherence']:.2f} (0.07–0.12 Hz)",
        ]
        if best is not None:
            lines += ["", best["summary"]]
        lines += ["", PPG_DISCLAIMER]
        self.ppg_summary.delete("1.0", "end")
        self.ppg_summary.insert("1.0", "\n".join(lines))

        ax_w, ax_hr, ax_psd = self.ppg_axes
        ax_w.clear()
        ax_hr.clear()
        ax_psd.clear()

        if rep.get("ppg_t_s") and rep.get("ppg_norm"):
            pt = np.asarray(rep["ppg_t_s"], dtype=np.float64)
            pv = np.asarray(rep["ppg_norm"], dtype=np.float64)
            ax_w.plot(pt, pv, lw=1.1, color="#1f8f7a", label="Filtered PPG")
            pks = np.asarray(rep.get("peak_t_s", []), dtype=np.float64)
            if pks.size > 0:
                pk_v = np.interp(pks, pt, pv)
                ax_w.scatter(pks, pk_v, s=26, color="#d62728", zorder=4, label="Detected beats")
            ax_w.set_title("PPG Pulse Waveform (last 15 s)")
            ax_w.set_xlabel("Time (s)")
            ax_w.set_ylabel("Norm. amp")
            ax_w.grid(True, alpha=0.3)
            ax_w.legend(loc="upper right", fontsize=8)
        else:
            ax_w.text(0.5, 0.5, f"Source: {rep.get('source', 'RR CSV')} (no raw PPG waveform)",
                      ha="center", va="center", transform=ax_w.transAxes)
            ax_w.set_title("Pulse Waveform")
            ax_w.set_axis_off()

        rt = np.asarray(rep.get("rr_t_s", []), dtype=np.float64)
        hr = np.asarray(rep.get("hr_bpm", []), dtype=np.float64)
        if rt.size > 1:
            ax_hr.plot(rt, hr, marker="o", ms=2.5, lw=1.2, color="#1f77b4")
            ax_hr.axhline(float(rep["mean_hr_bpm"]), color="#888888", ls=":", lw=0.9)
        ax_hr.set_title("Instantaneous Heart Rate (RSA tachogram)")
        ax_hr.set_xlabel("Time (s)")
        ax_hr.set_ylabel("HR (bpm)")
        ax_hr.grid(True, alpha=0.3)

        hf = np.asarray(rep.get("hrv_freq_hz", []), dtype=np.float64)
        hp = np.asarray(rep.get("hrv_psd_ms2_per_hz", []), dtype=np.float64)
        if hf.size > 1:
            ax_psd.axvspan(0.07, 0.12, color="#5ef2c4", alpha=0.22, label="Resonance band (0.07–0.12 Hz)")
            ax_psd.plot(hf, hp, lw=1.3, color="#2ca02c", label="HRV PSD")
            pk_hz = float(rep["peak_hrv_freq_hz"])
            ax_psd.axvline(pk_hz, color="#d62728", ls="--", lw=1.0, label=f"Peak {pk_hz:.3f} Hz ({pk_hz*60:.1f} bpm)")
            ax_psd.set_xlim(0.0, 0.45)
            ax_psd.legend(loc="upper right", fontsize=8)
        ax_psd.set_title("HRV Power Spectral Density")
        ax_psd.set_xlabel("Frequency (Hz)")
        ax_psd.set_ylabel("PSD (ms²/Hz)")
        ax_psd.grid(True, alpha=0.3)
        self.ppg_canvas.draw_idle()

    def _ppg_sync_to_sound(self) -> None:
        best = select_best_resonance_trial(self.ppg_trials)
        if best is not None:
            rec_hz = float(best["recommended_breath_rate_hz"])
            rec_bpm = float(best["recommended_breath_rate_bpm"])
        elif self.ppg_report is not None:
            bpm = self.ppg_report.get("breath_rate_bpm") or self.ppg_report.get("peak_hrv_bpm", 5.5)
            rec_bpm = float(bpm)
            rec_hz = rec_bpm / 60.0
        else:
            if not self.sync:
                messagebox.showinfo("HBME", "Record a pulse trial (or load an RR-interval CSV) first.")
            return
        self.snd_source.set("direct")
        self.snd_mode.set("sound")
        self.snd_preset.set("breath-pad")
        self.snd_breath.set(f"{rec_hz:.4f}")
        self._snd_source_changed()
        if not self.sync:
            self.nb.select(2)
        self.set_status(
            f"Synced Sound tab breath-pad to {rec_bpm:.1f} breaths/min ({rec_hz:.4f} Hz) — click Generate & Play"
        )

    # -------------------------------------------------------------- info tab
    def _build_info_tab(self, nb: ttk.Notebook) -> None:
        tab = ttk.Frame(nb, padding=12)
        nb.add(tab, text="  About  ")
        txt = tk.Text(tab, wrap="word", relief="flat", background="#f6f6f6", font=("TkFixedFont", 10))
        txt.pack(fill="both", expand=True)
        try:
            info = self.cli(["info"]).stdout
        except Exception as exc:  # noqa: BLE001
            info = f"Could not query engine: {exc}"
        txt.insert("1.0", f"HBME Workstation\n\n{info}\nGUI workdir: {self.workdir}\n"
                          f"Audio player: {self.player_cmd[0] if self.player_cmd else 'none found'}\n\n{SCOPE_NOTE}\n")
        txt.configure(state="disabled")

    def close(self) -> None:
        self._ppg_stop_pacer()
        self.stop_live_spectrogram()
        self.stop_audio()
        if self.phone_server is not None:
            self.phone_server.stop()
            self.phone_server = None
        shutil.rmtree(self.workdir, ignore_errors=True)
        self.root.destroy()


def self_test(hbme: Path) -> int:
    """Drive every tab end-to-end against generated fixtures, then exit."""
    root = tk.Tk()
    root.withdraw()
    app = HbmeWorkstation(root, hbme, sync=True)
    try:
        app.fp_input.set(str(FIXTURES / "fp_curved_whorl_500ppi.png"))
        app.fp_analyze()
        assert app.fp_report and app.fp_report["summary"]["valid_patch_count"] > 0
        assert "cycles/mm" in app.fp_summary.get("1.0", "end")

        # Test ROI crop + min/max frequency band controls.
        app.fp_roi = (64, 64, 256, 256)
        app.fp_min_freq.set("0.05")
        app.fp_max_freq.set("0.30")
        app.fp_analyze()
        assert app.fp_report and "ROI: 192×192" in app.fp_summary.get("1.0", "end")
        assert "Freq band:" in app.fp_summary.get("1.0", "end")
        assert app.fp_report["summary"]["median_ridge_frequency_cycles_per_px"] >= 0.05
        app.fp_roi = None
        app.fp_min_freq.set("")
        app.fp_max_freq.set("")

        app.vib_input.set(str(FIXTURES / "vib_3axis_m_s2.csv"))
        app.vib_analyze()
        assert app.vib_report and abs(app.vib_report["channels"][0]["dominant_frequency_hz"] - 25.0) < 1.0

        app.snd_source.set("direct")
        app.snd_freq.set("432")
        app.snd_preset.set("warm-bowl")
        app.snd_duration.set("2")
        app.snd_generate(play=False)
        assert app.synth_report and app.synth_report["parameters"]["channel_count"] == 2
        data, fs = read_wav(app.synth_wav)
        peak = np.fft.rfftfreq(data.shape[0], 1.0 / fs)[int(np.argmax(np.abs(np.fft.rfft(data[:, 0]))))]
        assert abs(peak - 432.0) <= 1.5, peak

        # Verify gapless equal-power loop has zero click/discontinuity at the wrap boundary.
        params = app.synth_report["parameters"]
        intro_pcm, loop_pcm = build_seamless_loop(
            data, fs, fade_ms=float(params["fade_ms"]), f0_hz=float(params["frequency_hz"])
        )
        assert len(intro_pcm) > 0 and len(loop_pcm) > 0
        body = np.frombuffer(loop_pcm, dtype="<i2").reshape(-1, data.shape[1]).astype(np.float64) / 32767.0
        max_step = float(np.max(np.abs(np.diff(body, axis=0))))
        wrap_step = float(np.max(np.abs(body[0] - body[-1])))
        assert wrap_step <= 2.5 * max(max_step, 1e-6), f"Loop boundary jump {wrap_step} > 2.5 * {max_step}"

        # Verify tanpura-drone at 136.1 Hz and seamless loop.
        app.snd_source.set("direct")
        app.snd_freq.set("136.1")
        app.snd_preset.set("tanpura-drone")
        app.snd_duration.set("2")
        app.snd_generate(play=False)
        assert app.synth_report and app.synth_report["waveform"] == "tanpura-drone"
        t_data, t_fs = read_wav(app.synth_wav)
        t_intro, t_loop = build_seamless_loop(t_data, t_fs, fade_ms=float(app.synth_report["parameters"]["fade_ms"]), f0_hz=136.1)
        assert len(t_intro) > 0 and len(t_loop) > 0

        # Verify autocorrelation pitch tracker locks onto fundamental (136.1 Hz), not 2nd harmonic!
        fs_v = 16000.0
        tv = np.arange(int(fs_v * 0.8)) / fs_v
        synth_voice = (
            0.35 * np.sin(2.0 * np.pi * 136.1 * tv)
            + 0.55 * np.sin(2.0 * np.pi * 272.2 * tv)
            + 0.25 * np.sin(2.0 * np.pi * 408.3 * tv)
        )
        est_f0, est_conf = estimate_voice_pitch_hz(synth_voice, fs_v)
        assert abs(est_f0 - 136.1) <= 1.0 and est_conf > 0.7, (est_f0, est_conf)

        # Verify PhoneMicServer HTTP upload endpoint end-to-end with synthetic 136.1 Hz voice WAV.
        import io
        import urllib.request

        buf = io.BytesIO()
        with wave.open(buf, "wb") as wf:
            wf.setnchannels(1)
            wf.setsampwidth(2)
            wf.setframerate(int(fs_v))
            pcm_bytes = np.clip(np.rint(synth_voice * 0.5 * 32767.0), -32768, 32767).astype("<i2").tobytes()
            wf.writeframes(pcm_bytes)
        srv = PhoneMicServer(
            app.workdir,
            app._on_phone_mic_wav,
            on_image_received=app._on_phone_image,
            on_accel_received=app._on_phone_accel,
            on_ppg_received=app._on_phone_ppg,
            host="127.0.0.1",
            port=0,
        )
        srv_port = srv.start()
        try:
            # 1. Voice WAV upload
            req = urllib.request.Request(
                f"http://127.0.0.1:{srv_port}/upload",
                data=buf.getvalue(),
                headers={"Content-Type": "audio/wav"},
                method="POST",
            )
            with urllib.request.urlopen(req, timeout=5) as resp:
                assert resp.status == 200
                payload = json.loads(resp.read().decode("utf-8"))
            assert payload["ok"] is True
            assert abs(float(payload["frequency_hz"]) - 136.1) <= 1.0, payload
            assert abs(app._last_phone_result[1] - 136.1) <= 1.0

            # 2. Camera fingerprint image upload
            fp_bytes = (FIXTURES / "fp_curved_whorl_500ppi.png").read_bytes()
            req_img = urllib.request.Request(
                f"http://127.0.0.1:{srv_port}/upload-image",
                data=fp_bytes,
                headers={"Content-Type": "image/png"},
                method="POST",
            )
            with urllib.request.urlopen(req_img, timeout=10) as resp:
                assert resp.status == 200
                img_payload = json.loads(resp.read().decode("utf-8"))
            assert img_payload["ok"] is True and img_payload["valid_patch_count"] > 0, img_payload

            # 3. Accelerometer upload (jittery ~60 Hz with 10 Hz sine on ax)
            rng = np.random.default_rng(7)
            t_j = np.cumsum(rng.uniform(14.0, 19.0, size=300))
            t_j = t_j - t_j[0]
            ax_j = 1.5 * np.sin(2.0 * np.pi * 10.0 * (t_j / 1000.0))
            ay_j = 0.2 * np.cos(2.0 * np.pi * 4.0 * (t_j / 1000.0))
            az_j = np.zeros_like(t_j)
            acc_body = json.dumps({
                "mode": "linear",
                "samples": [[float(t_j[k]), float(ax_j[k]), float(ay_j[k]), float(az_j[k])] for k in range(t_j.size)],
            }).encode("utf-8")
            req_acc = urllib.request.Request(
                f"http://127.0.0.1:{srv_port}/upload-accel",
                data=acc_body,
                headers={"Content-Type": "application/json"},
                method="POST",
            )
            with urllib.request.urlopen(req_acc, timeout=10) as resp:
                assert resp.status == 200
                acc_payload = json.loads(resp.read().decode("utf-8"))
            assert acc_payload["ok"] is True
            assert abs(float(acc_payload["peaks_hz"][0]) - 10.0) <= 1.5, acc_payload

            # 4. PPG / HRV upload (30 fps, 60 s synthetic pulse @ 66 bpm w/ ±6 bpm RSA @ 0.095 Hz = 5.7 bpm)
            t_ppg = np.arange(0, 60.0, 1.0 / 30.0, dtype=np.float64)
            hr_inst = 66.0 + 6.0 * np.sin(2.0 * np.pi * 0.095 * t_ppg)
            phase_ppg = 2.0 * np.pi * np.cumsum(hr_inst / 60.0) / 30.0
            # Inverted red intensity (systolic drop = blood volume peak).
            red_ppg = 180.0 - 4.0 * np.cos(phase_ppg) - 1.0 * np.cos(2.0 * phase_ppg - 0.5)
            ppg_body = json.dumps({
                "breath_rate_bpm": 5.7,
                "samples": [[float(t_ppg[k] * 1000.0), float(red_ppg[k]), 40.0] for k in range(t_ppg.size)],
            }).encode("utf-8")
            req_ppg = urllib.request.Request(
                f"http://127.0.0.1:{srv_port}/upload-ppg",
                data=ppg_body,
                headers={"Content-Type": "application/json"},
                method="POST",
            )
            with urllib.request.urlopen(req_ppg, timeout=10) as resp:
                assert resp.status == 200
                ppg_payload = json.loads(resp.read().decode("utf-8"))
            assert ppg_payload["ok"] is True, ppg_payload
            assert abs(float(ppg_payload["mean_hr_bpm"]) - 66.0) <= 2.0, ppg_payload
            assert abs(float(ppg_payload["peak_hrv_freq_hz"]) - 0.095) <= 0.02, ppg_payload
            assert float(ppg_payload["resonance_coherence"]) > 0.55, ppg_payload
            assert ppg_payload["quality_grade"] == "PASS", ppg_payload
        finally:
            srv.stop()

        # Verify negative PPG check (flat/noisy non-pulsatile signal rejected).
        try:
            analyze_ppg_samples([[float(k * 33.3), 150.0 + 0.01 * np.sin(k)] for k in range(600)])
        except ValueError:
            pass
        else:
            raise AssertionError("analyze_ppg_samples accepted non-pulsatile signal")

        # Verify stepped resonance trial selection & Sound tab breath-pad sync.
        fake_trials = [
            {"breath_rate_bpm": 6.5, "resonance_band_power_ms2": 180.0, "rsa_amplitude_bpm": 5.0, "quality_grade": "PASS"},
            {"breath_rate_bpm": 5.7, "resonance_band_power_ms2": 620.0, "rsa_amplitude_bpm": 11.0, "quality_grade": "PASS"},
            {"breath_rate_bpm": 4.5, "resonance_band_power_ms2": 290.0, "rsa_amplitude_bpm": 6.5, "quality_grade": "PASS"},
        ]
        app.ppg_trials = fake_trials
        best_res = select_best_resonance_trial(fake_trials)
        assert best_res is not None and abs(best_res["recommended_breath_rate_bpm"] - 5.7) < 1e-6
        app._ppg_sync_to_sound()
        assert app.snd_preset.get() == "breath-pad"
        assert abs(float(app.snd_breath.get()) - 0.095) <= 0.001
        app.snd_duration.set("2")
        app.snd_generate(play=False)
        assert app.synth_report and abs(float(app.synth_report["parameters"]["breath_rate_hz"]) - 0.095) <= 0.001

        app.snd_source.set("fingerprint")
        app.snd_preset.set("sine")
        app.snd_generate(play=False)
        assert app.synth_report["source"]["type"] == "fingerprint_report"

        app.snd_source.set("vibration")
        app.snd_mode.set("vibration")
        app.snd_preset.set("smooth-pulse")
        app.snd_generate(play=False)
        assert abs(app.synth_report["parameters"]["frequency_hz"] - 25.0) < 1.0

        # Verify Archimedean spiral fixture + virtual sliding-finger tactile simulator.
        app.fp_load_image_defaults(FIXTURES / "fp_archimedean_spiral_500ppi.png")
        app.fp_ppi_x.set("500")
        app.fp_ppi_y.set("500")
        app.fp_patch.set("64")
        app.fp_step.set("32")
        app.fp_analyze()
        assert app.fp_report and app.fp_report["summary"]["valid_patch_count"] > 0
        assert "cycles/mm" in app.fp_summary.get("1.0", "end")
        sim_meta = app.fp_run_tactile_sim(velocity_mm_s=60.0, angle_deg=0.0, offset_frac=0.0)
        assert sim_meta is not None and sim_meta["simulated"] is True
        assert app.vib_report is not None
        sim_peak = float(app.vib_report["channels"][0]["dominant_frequency_hz"])
        assert abs(sim_peak - 135.83) <= 10.0, f"Unexpected spiral tactile peak: {sim_peak}"

        # Verify explicit drawn scan-line endpoints on the spiral (staying on FP tab).
        sim_ep = app.fp_run_tactile_sim(
            velocity_mm_s=60.0,
            line_endpoints_px=((20.0, 160.0), (300.0, 160.0)),
            switch_tab=False,
        )
        assert sim_ep is not None and "[SIMULATED]" in app.fp_tactile_status.get()
        assert abs(float(app.vib_report["channels"][0]["dominant_frequency_hz"]) - 135.83) <= 10.0

        # Verify pure-NumPy STFT spectrogram helper on synthetic 25 Hz sine.
        fs_stft = 500.0
        t_stft = np.arange(1024, dtype=np.float64) / fs_stft
        y_stft = np.sin(2.0 * np.pi * 25.0 * t_stft)
        ts_stft, fb_stft, sp_stft = compute_stft_db(y_stft, fs_stft, nperseg=256)
        assert sp_stft.shape == (fb_stft.size, ts_stft.size)
        peak_stft_hz = float(fb_stft[int(np.argmax(np.mean(sp_stft, axis=1)))])
        assert abs(peak_stft_hz - 25.0) <= 3.0, peak_stft_hz

        # Verify Experiments tab: repeatability + null CV rendering + cross-modal compare.
        demo_fps = app._exp_generate_demo_fp()
        demo_vibs = app._exp_generate_demo_vib()
        app._exp_clear("rep")
        app.exp_rep_metric.set("fp_freq_mm")
        for p in demo_fps:
            app._exp_append_path("rep", p)
        app.exp_run_repeatability()
        assert app.exp_rep_report and app.exp_rep_report["count"] == 3
        assert app.exp_rep_report["unit"] == "cycles/mm"
        null_cv_rep = dict(app.exp_rep_report)
        null_cv_rep["cv_percent"] = None
        app._exp_render_repeatability(null_cv_rep, [2.0, 2.1, 1.9])
        assert "N/A" in app.exp_rep_summary.get("1.0", "end")

        app._exp_clear("x")
        app._exp_clear("y")
        app.exp_x_metric.set("fp_freq_mm")
        app.exp_y_metric.set("vib_peak_hz")
        for p in demo_fps:
            app._exp_append_path("x", p)
        for p in demo_vibs:
            app._exp_append_path("y", p)
        app.exp_run_compare()
        assert app.exp_cmp_report is not None
        assert app.exp_cmp_report["exploratory_only"] is True
        assert app.exp_cmp_report["causation_implied"] is False
        assert app.exp_cmp_report["x"]["unit"] == "cycles/mm"
        assert app.exp_cmp_report["y"]["unit"] == "Hz"

        # Verify auto_detect_fp_params + full end-to-end auto-pipeline on Archimedean spiral.
        det_sp = auto_detect_fp_params(FIXTURES / "fp_archimedean_spiral_500ppi.png")
        assert det_sp["roi"] is None, det_sp
        assert det_sp["patch_size"] == 64, det_sp
        assert abs(float(det_sp["f_est"]) - 0.115) < 0.02, det_sp

        app.fp_load_image_defaults(FIXTURES / "fp_archimedean_spiral_500ppi.png")
        app.fp_ppi_x.set("500")
        app.fp_ppi_y.set("500")
        app.fp_auto_run_all(auto_detect=True)
        assert app.fp_report is not None and app.fp_report_roi is None
        assert app.fp_sim_line is not None
        assert app.vib_report is not None
        auto_peak = float(app.vib_report["channels"][0]["dominant_frequency_hz"])
        assert abs(auto_peak - 135.83) <= 10.0, f"Unexpected auto-pipeline peak: {auto_peak}"
        assert app.synth_report is not None
        assert abs(float(app.synth_report["parameters"]["frequency_hz"]) - auto_peak) < 1e-6

        # Regression test for ROI overlay alignment bug: changing fp_roi without
        # re-analyzing must NOT shift fp_report_roi when re-rendering.
        app.fp_roi = (40, 40, 280, 280)
        assert app.fp_report_roi is None
        app._fp_render(FIXTURES / "fp_archimedean_spiral_500ppi.png", app.fp_report, app.fp_report_roi)
        assert "ROI:" not in app.fp_summary.get("1.0", "end")
        app.fp_roi = None

        out_png = Path(tempfile.gettempdir()) / "hbme_gui_selftest.png"
        app.fp_fig.savefig(out_png, dpi=80)
        print(f"GUI self-test: PASS (screenshot of fingerprint plot: {out_png})")
        return 0
    finally:
        app.close()


def main() -> int:
    parser = argparse.ArgumentParser(description="HBME Workstation GUI")
    parser.add_argument("--hbme", help="Path to the hbme executable")
    parser.add_argument("--image", help="Preload an image in the Fingerprint tab")
    parser.add_argument("--auto-analyze", action="store_true", help="Automatically analyze --image on startup")
    parser.add_argument("--phone-mic", action="store_true", help="Start USB phone microphone bridge and open on phone")
    parser.add_argument("--self-test", action="store_true", help="Run a non-interactive end-to-end check")
    args = parser.parse_args()
    try:
        hbme = find_hbme(args.hbme)
    except FileNotFoundError as exc:
        print(exc, file=sys.stderr)
        return 2
    if args.self_test:
        return self_test(hbme)
    root = tk.Tk()
    app = HbmeWorkstation(root, hbme)
    if args.image:
        app.fp_load_image_defaults(Path(args.image))
        if args.auto_analyze:
            root.after(150, lambda: app.fp_auto_run_all(auto_detect=True) if app.auto_pipeline.get() else app.fp_analyze())
    if args.phone_mic:
        root.after(250, app.snd_phone_mic)
    root.mainloop()
    return 0


if __name__ == "__main__":
    sys.exit(main())
