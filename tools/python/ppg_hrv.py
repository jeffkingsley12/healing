#!/usr/bin/env python3
"""Pure-NumPy photoplethysmography (PPG) & HRV resonance frequency analyzer.

Designed for HBME's USB Phone Companion (30 fps rear-camera + flash PPG on
smartphones such as the Samsung Galaxy S10 5G) as well as standard RR-interval
CSV exports from ECG chest straps.

Scientific & safety disclaimer:
Smartphone camera PPG is a wellness/research biofeedback signal — it is NOT a
medical ECG and is NOT intended to diagnose, monitor, or treat any medical
condition. Paced resonance breathing (~0.075–0.11 Hz, 4.5–6.5 breaths/min) is
measured empirically from beat-to-beat heart rate oscillations (RSA).
"""

from __future__ import annotations

import math
from pathlib import Path

import numpy as np

PPG_DISCLAIMER = (
    "Research/wellness biofeedback estimate only — NOT a medical ECG or diagnosis. "
    "Camera PPG is sensitive to finger pressure and motion."
)


def _zero_phase_bandpass(
    sig: np.ndarray,
    fs: float,
    low_hz: float = 0.65,
    high_hz: float = 3.5,
    trans_hz: float = 0.15,
) -> np.ndarray:
    """Zero-phase FFT band-pass filter with raised-cosine transition edges."""
    n = sig.size
    freqs = np.fft.rfftfreq(n, d=1.0 / fs)
    H = np.zeros_like(freqs, dtype=np.float64)

    pass_mask = (freqs >= low_hz) & (freqs <= high_hz)
    H[pass_mask] = 1.0

    lo_lo = max(0.0, low_hz - trans_hz)
    lo_mask = (freqs >= lo_lo) & (freqs < low_hz)
    if np.any(lo_mask) and low_hz > lo_lo:
        x = (freqs[lo_mask] - lo_lo) / (low_hz - lo_lo)
        H[lo_mask] = 0.5 * (1.0 - np.cos(math.pi * x))

    hi_hi = high_hz + trans_hz
    hi_mask = (freqs > high_hz) & (freqs <= hi_hi)
    if np.any(hi_mask) and hi_hi > high_hz:
        x = (freqs[hi_mask] - high_hz) / (hi_hi - high_hz)
        H[hi_mask] = 0.5 * (1.0 + np.cos(math.pi * x))

    return np.fft.irfft(np.fft.rfft(sig) * H, n=n)


def _compute_hrv_from_rr(
    t_rr_s: np.ndarray,
    rr_ms: np.ndarray,
    breath_rate_bpm: float | None,
    cardiac_snr: float,
    duration_s: float,
    effective_fps: float,
    source: str,
    ppg_trace: dict[str, list[float]] | None = None,
) -> dict[str, object]:
    if rr_ms.size < 12:
        raise ValueError(f"Too few cardiac beats detected ({rr_ms.size} < 12); hold fingertip gently and steadily.")

    # Reject non-physiological intervals outside [350, 1600] ms (37.5–171 bpm).
    phys_ok = (rr_ms >= 350.0) & (rr_ms <= 1600.0)
    # Local median artifact rejection (window=5, >25% deviation).
    local_ok = np.ones(rr_ms.size, dtype=bool)
    half_w = 2
    for i in range(rr_ms.size):
        lo = max(0, i - half_w)
        hi = min(rr_ms.size, i + half_w + 1)
        med = float(np.median(rr_ms[lo:hi]))
        if med <= 0.0 or abs(rr_ms[i] - med) > 0.25 * med:
            local_ok[i] = False

    clean_mask = phys_ok & local_ok
    artifact_fraction = float(1.0 - np.mean(clean_mask))
    t_clean = t_rr_s[clean_mask]
    rr_clean = rr_ms[clean_mask]
    if rr_clean.size < 12:
        raise ValueError(
            f"Too many beat artifacts ({100.0 * artifact_fraction:.0f}% rejected, "
            f"{rr_clean.size} clean beats left). Rest finger lightly and avoid moving."
        )

    med_rr = float(np.median(rr_clean))
    mean_rr = float(np.mean(rr_clean))
    mean_hr = 60000.0 / med_rr
    sdnn = float(np.std(rr_clean, ddof=1)) if rr_clean.size >= 2 else 0.0
    diffs = np.diff(rr_clean)
    rmssd = float(np.sqrt(np.mean(diffs * diffs))) if diffs.size >= 1 else 0.0
    inst_hr = 60000.0 / rr_clean
    rsa_amp = float(np.percentile(inst_hr, 90) - np.percentile(inst_hr, 10))

    # Frequency-domain HRV PSD on uniform 4.0 Hz tachogram grid.
    fs_rr = 4.0
    t_start = float(t_clean[0])
    t_end = float(t_clean[-1])
    t_uni = np.arange(t_start, t_end, 1.0 / fs_rr, dtype=np.float64)
    if t_uni.size < 32:
        raise ValueError("Clean RR interval span too short for HRV spectral analysis.")
    rr_uni = np.interp(t_uni, t_clean, rr_clean)
    # Linear detrend.
    tx = t_uni - np.mean(t_uni)
    denom = float(np.dot(tx, tx))
    slope = float(np.dot(tx, rr_uni - np.mean(rr_uni)) / denom) if denom > 1e-12 else 0.0
    rr_det = (rr_uni - np.mean(rr_uni)) - slope * tx

    # Zero-pad to improve frequency display resolution while normalizing density by true window energy.
    w = np.hanning(rr_det.size)
    win_energy = float(np.sum(w * w))
    n_fft = max(512, 1 << int(math.ceil(math.log2(rr_det.size * 2))))
    spec = np.fft.rfft(rr_det * w, n=n_fft)
    psd = (np.abs(spec) ** 2) / (fs_rr * max(win_energy, 1e-12))
    if psd.size > 2:
        psd[1:-1] *= 2.0
    freqs = np.fft.rfftfreq(n_fft, d=1.0 / fs_rr)

    def band_power(f_lo: float, f_hi: float) -> float:
        m = (freqs >= f_lo) & (freqs <= f_hi)
        if np.count_nonzero(m) < 2:
            return 0.0
        return float(np.trapezoid(psd[m], freqs[m]))

    lf_power = band_power(0.04, 0.15)
    hf_power = band_power(0.15, 0.40)
    res_power = band_power(0.07, 0.12)
    tot_power = band_power(0.04, 0.40)
    coherence = res_power / max(tot_power, 1e-12)

    band_mask = (freqs >= 0.04) & (freqs <= 0.40)
    f_band = freqs[band_mask]
    p_band = psd[band_mask]
    peak_idx = int(np.argmax(p_band))
    peak_hz = float(f_band[peak_idx])
    peak_bpm = peak_hz * 60.0

    # Quality grade.
    if artifact_fraction <= 0.08 and cardiac_snr >= 6.0 and rr_clean.size >= 20:
        grade = "PASS"
    elif artifact_fraction <= 0.20 and cardiac_snr >= 3.0:
        grade = "WARN"
    else:
        grade = "REJECT"

    disp_mask = freqs <= 0.45
    report: dict[str, object] = {
        "schema": "hbme.ppg_hrv.report.v0.1",
        "source": source,
        "breath_rate_bpm": float(breath_rate_bpm) if (breath_rate_bpm and breath_rate_bpm > 0.0) else None,
        "duration_s": round(float(duration_s), 2),
        "effective_fps": round(float(effective_fps), 2),
        "total_beats": int(rr_ms.size + 1),
        "clean_intervals": int(rr_clean.size),
        "artifact_fraction": round(artifact_fraction, 4),
        "cardiac_snr": round(float(cardiac_snr), 2),
        "quality_grade": grade,
        "mean_hr_bpm": round(mean_hr, 2),
        "mean_rr_ms": round(mean_rr, 2),
        "sdnn_ms": round(sdnn, 2),
        "rmssd_ms": round(rmssd, 2),
        "rsa_amplitude_bpm": round(rsa_amp, 2),
        "lf_power_ms2": round(lf_power, 2),
        "hf_power_ms2": round(hf_power, 2),
        "resonance_band_power_ms2": round(res_power, 2),
        "total_band_power_ms2": round(tot_power, 2),
        "resonance_coherence": round(coherence, 4),
        "peak_hrv_freq_hz": round(peak_hz, 4),
        "peak_hrv_bpm": round(peak_bpm, 2),
        "rr_t_s": [round(float(v), 3) for v in (t_clean - t_clean[0])],
        "hr_bpm": [round(float(v), 2) for v in inst_hr],
        "hrv_freq_hz": [round(float(v), 5) for v in freqs[disp_mask]],
        "hrv_psd_ms2_per_hz": [round(float(v), 4) for v in psd[disp_mask]],
        "disclaimer": PPG_DISCLAIMER,
    }
    if ppg_trace is not None:
        report.update(ppg_trace)
    return report


def analyze_ppg_samples(
    samples: list[list[float]] | np.ndarray,
    breath_rate_bpm: float | None = None,
) -> dict[str, object]:
    """Analyze smartphone camera PPG samples ([t_ms, red] or [t_ms, red, green])."""
    arr = np.asarray(samples, dtype=np.float64)
    if arr.ndim != 2 or arr.shape[1] < 2:
        raise ValueError("PPG samples must be a 2D array with columns [t_ms, red, ...].")
    if not np.all(np.isfinite(arr)):
        raise ValueError("PPG data contains non-finite values.")
    if arr.shape[0] < 120:
        raise ValueError(f"Too few PPG frames ({arr.shape[0]}); record for at least 15 seconds.")

    t_ms = arr[:, 0] - arr[0, 0]
    keep = np.concatenate(([True], np.diff(t_ms) > 0.0))
    t_ms = t_ms[keep]
    red = arr[keep, 1]
    if t_ms.size < 120:
        raise ValueError("Too few strictly increasing PPG timestamps.")

    duration_s = float(t_ms[-1]) / 1000.0
    if duration_s < 15.0:
        raise ValueError(f"PPG recording too short ({duration_s:.1f} s < 15.0 s).")
    effective_fps = float(t_ms.size - 1) / duration_s
    if effective_fps < 12.0:
        raise ValueError(f"PPG frame rate too low ({effective_fps:.1f} fps < 12 fps).")

    # Resample onto uniform 100 Hz grid and invert (-red: blood volume absorbs light).
    fs = 100.0
    t_src_s = t_ms / 1000.0
    n_uni = int(math.floor(duration_s * fs)) + 1
    t_uni = np.arange(n_uni, dtype=np.float64) / fs
    raw_u = -np.interp(t_uni, t_src_s, red)
    raw_u = raw_u - np.mean(raw_u)
    if float(np.std(raw_u)) < 1e-6:
        raise ValueError("PPG signal is flat — cover the rear camera lens AND flash gently with your fingertip.")

    # Smooth linear detrend before band-pass.
    tx = t_uni - np.mean(t_uni)
    slope = float(np.dot(tx, raw_u) / max(float(np.dot(tx, tx)), 1e-12))
    raw_u = raw_u - slope * tx

    filt = _zero_phase_bandpass(raw_u, fs, low_hz=0.65, high_hz=3.5, trans_hz=0.15)
    # Trim 1 s edge transients for SNR & peak detection.
    trim = min(int(round(1.0 * fs)), filt.size // 8)
    core = filt[trim : filt.size - trim] if trim > 0 else filt
    t_core = t_uni[trim : filt.size - trim] if trim > 0 else t_uni

    std_core = float(np.std(core))
    if std_core < 1e-6:
        raise ValueError("No cardiac pulse detected in the PPG band (0.65–3.5 Hz).")

    # Cardiac spectral SNR check.
    w = np.hanning(core.size)
    spec_p = np.abs(np.fft.rfft(core * w)) ** 2
    spec_f = np.fft.rfftfreq(core.size, d=1.0 / fs)
    card_mask = (spec_f >= 0.65) & (spec_f <= 3.5)
    noise_mask = (spec_f >= 0.5) & (spec_f <= 6.0)
    peak_p = float(np.max(spec_p[card_mask]))
    f_hr_peak = float(spec_f[card_mask][int(np.argmax(spec_p[card_mask]))])
    med_p = float(np.median(spec_p[noise_mask]))
    cardiac_snr = peak_p / max(med_p, 1e-18)
    if cardiac_snr < 3.0:
        raise ValueError(
            f"Weak or non-pulsatile PPG signal (SNR {cardiac_snr:.1f} < 3.0). "
            "Cover both rear camera and flash lightly without pressing hard."
        )

    # Local systolic peak detection with adaptive refractory period & parabolic refinement.
    min_dist = max(int(round(0.35 * fs)), int(round((0.55 / max(f_hr_peak, 0.7)) * fs)))
    height_thr = 0.25 * std_core
    candidates: list[int] = []
    for i in range(1, core.size - 1):
        v = core[i]
        if v >= height_thr and v >= core[i - 1] and v > core[i + 1]:
            if not candidates or (i - candidates[-1]) >= min_dist:
                candidates.append(i)
            elif v > core[candidates[-1]]:
                candidates[-1] = i

    peak_times: list[float] = []
    for idx in candidates:
        t_pk = float(t_core[idx])
        if 0 < idx < core.size - 1:
            ym, y0, yp = float(core[idx - 1]), float(core[idx]), float(core[idx + 1])
            denom = ym - 2.0 * y0 + yp
            if abs(denom) > 1e-12:
                delta = 0.5 * (ym - yp) / denom
                if -0.5 <= delta <= 0.5:
                    t_pk += delta / fs
        peak_times.append(t_pk)

    peak_t_s = np.asarray(peak_times, dtype=np.float64)
    if peak_t_s.size < 13:
        raise ValueError(f"Only {peak_t_s.size} peaks detected; keep your fingertip steady for the full recording.")

    rr_ms = np.diff(peak_t_s) * 1000.0
    t_rr_s = 0.5 * (peak_t_s[:-1] + peak_t_s[1:])

    # Save normalized last 15 s PPG trace downsampled to ~25 Hz for crisp plotting.
    tail_s = 15.0
    tail_start = max(float(t_core[0]), float(t_core[-1]) - tail_s)
    t_mask = t_core >= tail_start
    stride = 4
    ppg_t = t_core[t_mask][::stride]
    ppg_sig = core[t_mask][::stride] / max(std_core, 1e-12)
    pk_tail = peak_t_s[peak_t_s >= tail_start]

    ppg_trace = {
        "ppg_t_s": [round(float(v), 3) for v in ppg_t],
        "ppg_norm": [round(float(v), 3) for v in ppg_sig],
        "peak_t_s": [round(float(v), 3) for v in pk_tail],
    }
    return _compute_hrv_from_rr(
        t_rr_s=t_rr_s,
        rr_ms=rr_ms,
        breath_rate_bpm=breath_rate_bpm,
        cardiac_snr=cardiac_snr,
        duration_s=duration_s,
        effective_fps=effective_fps,
        source="phone_camera_ppg",
        ppg_trace=ppg_trace,
    )


def analyze_rr_intervals_csv(
    csv_path: Path,
    breath_rate_bpm: float | None = None,
) -> dict[str, object]:
    """Analyze a standard RR-interval CSV file (columns: rr_ms or ibi_ms, optional time_s)."""
    data = np.genfromtxt(csv_path, delimiter=",", names=True)
    names = list(data.dtype.names or ())
    if not names:
        raise ValueError("CSV must contain a header row with an rr_ms or ibi_ms column.")
    rr_col = None
    for cand in names:
        low = cand.lower()
        if "rr" in low or "ibi" in low:
            rr_col = cand
            break
    if rr_col is None:
        rr_col = names[0]
    rr_ms = np.atleast_1d(np.asarray(data[rr_col], dtype=np.float64))
    if not np.all(np.isfinite(rr_ms)):
        raise ValueError("RR-interval CSV contains non-finite values.")
    # Heuristic: if values look like seconds (< 3.0), convert to ms.
    if float(np.median(rr_ms)) < 3.0:
        rr_ms = rr_ms * 1000.0
    t_rr_s = np.cumsum(rr_ms) / 1000.0
    t_rr_s = t_rr_s - t_rr_s[0]
    duration_s = float(np.sum(rr_ms)) / 1000.0
    return _compute_hrv_from_rr(
        t_rr_s=t_rr_s,
        rr_ms=rr_ms,
        breath_rate_bpm=breath_rate_bpm,
        cardiac_snr=10.0,
        duration_s=duration_s,
        effective_fps=0.0,
        source=f"rr_csv:{csv_path.name}",
        ppg_trace=None,
    )


def select_best_resonance_trial(trials: list[dict[str, object]]) -> dict[str, object] | None:
    """Pick the best non-rejected trial by resonance-band power (0.07–0.12 Hz)."""
    valid = [
        (i, t) for i, t in enumerate(trials)
        if t.get("quality_grade") != "REJECT"
    ]
    if not valid:
        return None
    best_idx, best = max(
        valid,
        key=lambda pair: (
            float(pair[1].get("resonance_band_power_ms2", 0.0)),
            float(pair[1].get("rsa_amplitude_bpm", 0.0)),
        ),
    )
    bpm = best.get("breath_rate_bpm")
    if bpm is not None and float(bpm) > 0.0:
        rec_bpm = float(bpm)
    else:
        rec_bpm = float(best.get("peak_hrv_bpm", 5.5))
    rec_hz = rec_bpm / 60.0
    return {
        "best_index": best_idx,
        "recommended_breath_rate_bpm": round(rec_bpm, 2),
        "recommended_breath_rate_hz": round(rec_hz, 4),
        "resonance_band_power_ms2": float(best.get("resonance_band_power_ms2", 0.0)),
        "rsa_amplitude_bpm": float(best.get("rsa_amplitude_bpm", 0.0)),
        "summary": (
            f"Best trial #{best_idx + 1}: {rec_bpm:.1f} breaths/min ({rec_hz:.4f} Hz), "
            f"res power {float(best.get('resonance_band_power_ms2', 0.0)):.0f} ms², "
            f"RSA {float(best.get('rsa_amplitude_bpm', 0.0)):.1f} bpm"
        ),
    }
