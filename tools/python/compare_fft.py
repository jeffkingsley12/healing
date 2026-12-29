#!/usr/bin/env python3
"""Independent NumPy/SciPy numerical validation for the HBME CLI."""

from __future__ import annotations

import argparse
import json
import math
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from scipy import signal as scipy_signal


def angular_diff_deg(a: float, b: float) -> float:
    d = abs(a - b) % 180.0
    if d > 90.0:
        d = 180.0 - d
    return d


def run_cli(hbme: Path, args: list[str], expect_ok: bool = True) -> subprocess.CompletedProcess[str]:
    proc = subprocess.run(
        [str(hbme), *args],
        text=True,
        capture_output=True,
        check=False,
    )
    if expect_ok and proc.returncode != 0:
        raise AssertionError(
            f"CLI failed unexpectedly ({proc.returncode}): {' '.join(args)}\nSTDERR: {proc.stderr}"
        )
    if not expect_ok and proc.returncode == 0:
        raise AssertionError(f"CLI succeeded unexpectedly on negative test: {' '.join(args)}")
    return proc


def check_scope_text(text: str, label: str) -> None:
    forbidden = [
        "brainwave frequency is",
        "eeg prediction",
        "diagnosis:",
        "therapeutic",
        "identity match score",
        "human frequency score",
    ]
    low = text.lower()
    for term in forbidden:
        assert term not in low, f"Forbidden claim phrase '{term}' found in {label}"


def verify_fingerprints(hbme: Path, fixtures: Path, manifest: dict, workdir: Path) -> None:
    for item in manifest["fingerprints"]:
        path = fixtures / item["file"]
        out_json = workdir / f"{item['file']}.json"
        out_csv = workdir / f"{item['file']}.csv"
        cmd = [
            "fingerprint", "analyze",
            "--input", str(path),
            "--patch-size", "64",
            "--patch-step", "32",
            "--json", str(out_json),
            "--csv", str(out_csv),
        ]
        # Test explicit CLI PPI on some files, embedded PNG pHYs on others, and unknown on PGM.
        if item["ppi_x"] is not None and not item["source_has_phys"]:
            cmd.extend(["--ppi-x", str(item["ppi_x"]), "--ppi-y", str(item["ppi_y"])])
        elif item["file"] == "fp_grating_0deg_500ppi.png":
            cmd.extend(["--ppi-x", str(item["ppi_x"]), "--ppi-y", str(item["ppi_y"])])

        run_cli(hbme, cmd)
        raw = out_json.read_text(encoding="utf-8")
        check_scope_text(raw, item["file"])
        report = json.loads(raw)
        summary = report["summary"]

        assert report["schema"] == "hbme.fingerprint.report.v0.1"
        assert "sha256" in report["input"] and len(report["input"]["sha256"]) == 64

        if item["ppi_x"] is None:
            assert summary["physical_scale_available"] is False
            assert "cycles_per_mm" not in json.dumps(summary), (
                f"cycles_per_mm leaked into summary when PPI unknown: {item['file']}"
            )
            for p in report["patches"]:
                assert "ridge_frequency_cycles_per_mm" not in p
        else:
            assert summary["physical_scale_available"] is True
            # When scale comes from PNG pHYs, pixels/meter is stored as an integer,
            # so 500 PPI rounds to 19685 px/m (499.999 PPI).
            reported_ppi_x = float(report["input"]["ppi_x"])
            if report["input"]["scale_source"] == "png_pHYs":
                assert abs(reported_ppi_x - item["ppi_x"]) < 0.02, (
                    f"PNG pHYs PPI drift too large for {item['file']}: {reported_ppi_x} vs {item['ppi_x']}"
                )
            else:
                assert abs(reported_ppi_x - item["ppi_x"]) < 1e-9
            expected_ratio = reported_ppi_x / 25.4
            if summary["valid_patch_count"] > 0:
                actual_ratio = (
                    summary["mean_ridge_frequency_cycles_per_mm"]
                    / summary["mean_ridge_frequency_cycles_per_px"]
                )
                assert abs(actual_ratio - expected_ratio) < 1e-6, (
                    f"Scale ratio mismatch for {item['file']}: {actual_ratio} vs {expected_ratio}"
                )

        if "expected_valid_fraction" in item:
            assert abs(summary["valid_area_fraction"] - item["expected_valid_fraction"]) < 1e-9
        if item["file"] == "fp_blank.png":
            assert report["quality"]["orientation_continuity"] is None, (
                f"Expected null orientation_continuity for blank image, got {report['quality']['orientation_continuity']}"
            )
        if "expected_valid_fraction_range" in item:
            lo, hi = item["expected_valid_fraction_range"]
            assert lo <= summary["valid_area_fraction"] <= hi

        if item["freq_cyc_per_px"] is not None:
            bin_width = 1.0 / 64.0
            err_f = abs(summary["median_ridge_frequency_cycles_per_px"] - item["freq_cyc_per_px"])
            assert err_f <= bin_width, f"Freq error {err_f} > 1 bin ({bin_width}) in {item['file']}"
            valid_angles = [p["ridge_orientation_deg"] for p in report["patches"] if p["valid"]]
            assert valid_angles
            ang_errs = [angular_diff_deg(a, item["angle_deg"]) for a in valid_angles]
            assert max(ang_errs) <= 3.0, f"Orientation error {max(ang_errs)} > 3 deg in {item['file']}"

        # Reproducibility check.
        out_json2 = workdir / f"{item['file']}.repeat.json"
        cmd2 = cmd.copy()
        cmd2[cmd2.index("--json") + 1] = str(out_json2)
        run_cli(hbme, cmd2)
        assert out_json.read_text(encoding="utf-8") == out_json2.read_text(encoding="utf-8"), (
            f"Non-deterministic JSON output for {item['file']}"
        )

    print(f"Fingerprint cross-validation: PASS ({len(manifest['fingerprints'])} fixtures)")


def verify_vibrations(hbme: Path, fixtures: Path, manifest: dict, workdir: Path) -> None:
    for item in manifest["vibrations"]:
        path = fixtures / item["file"]
        out_json = workdir / f"{item['file']}.json"
        out_csv = workdir / f"{item['file']}.csv"
        cmd = [
            "vibration", "analyze",
            "--input", str(path),
            "--sample-rate", str(item["sample_rate_hz"]),
            "--units", item["units"],
            "--channels", ",".join(item["channels"]),
            "--segment-length", str(item["segment_length"]),
            "--overlap", "0.5",
            "--window", item["window"],
            "--detrend", item["detrend"],
            "--json", str(out_json),
            "--csv", str(out_csv),
        ]
        run_cli(hbme, cmd)
        raw = out_json.read_text(encoding="utf-8")
        check_scope_text(raw, item["file"])
        report = json.loads(raw)

        # Load CSV independently with NumPy and compare against scipy.signal.welch.
        data = np.genfromtxt(path, delimiter=",", names=True)
        scale = 9.80665 if item["units"] == "g" else 1.0
        col_names = [n for n in data.dtype.names if n != "time_s"]
        fs = float(item["sample_rate_hz"])
        nperseg = int(item["segment_length"])
        df = fs / nperseg

        assert abs(report["summary"]["frequency_resolution_hz"] - df) < 1e-12
        assert abs(report["summary"]["nyquist_frequency_hz"] - 0.5 * fs) < 1e-12

        detrend_arg = "constant" if item["detrend"] == "mean" else item["detrend"]
        max_rel_err = 0.0

        for idx, (col_name, ch_rep) in enumerate(zip(col_names, report["channels"])):
            sig = np.asarray(data[col_name], dtype=np.float64) * scale
            if sig.ndim == 0:
                sig = sig.reshape(1)
            f_ref, psd_ref = scipy_signal.welch(
                sig,
                fs=fs,
                window=item["window"],
                nperseg=nperseg,
                noverlap=nperseg // 2,
                detrend=detrend_arg,
                scaling="density",
            )
            f_hbme = np.asarray(report["frequency_hz"], dtype=np.float64)
            psd_hbme = np.asarray(ch_rep["psd_m_s4_per_hz"], dtype=np.float64)

            assert f_hbme.shape == f_ref.shape
            assert np.max(np.abs(f_hbme - f_ref)) < 1e-10
            denom = np.maximum(psd_ref, 1e-12)
            rel_err = float(np.max(np.abs(psd_hbme - psd_ref) / denom))
            max_rel_err = max(max_rel_err, rel_err)
            assert rel_err < 1e-6, f"Welch PSD mismatch in {item['file']} ch{idx}: rel_err={rel_err}"

            peak_err = abs(ch_rep["dominant_frequency_hz"] - item["expected_peaks_hz"][idx])
            assert peak_err <= df, f"Peak freq error {peak_err} > df ({df}) in {item['file']} ch{idx}"

            if idx == 0:
                rms_ref = float(item["expected_rms_ch0"])
                rms_rel = abs(ch_rep["rms_acceleration_m_s2"] - rms_ref) / rms_ref
                assert rms_rel <= 0.03, f"RMS rel error {rms_rel:.4%} > 3% in {item['file']}"

        # Reproducibility check.
        out_json2 = workdir / f"{item['file']}.repeat.json"
        cmd2 = cmd.copy()
        cmd2[cmd2.index("--json") + 1] = str(out_json2)
        run_cli(hbme, cmd2)
        assert out_json.read_text(encoding="utf-8") == out_json2.read_text(encoding="utf-8")

        print(f"  {item['file']}: max Welch PSD rel err vs SciPy = {max_rel_err:.3e}")

    print(f"Vibration cross-validation: PASS ({len(manifest['vibrations'])} fixtures)")


def verify_negative_cases(hbme: Path, fixtures: Path, manifest: dict) -> None:
    for item in manifest["negative_cases"]:
        path = fixtures / item["file"]
        if item["kind"] == "vibration":
            run_cli(
                hbme,
                [
                    "vibration", "analyze",
                    "--input", str(path),
                    "--sample-rate", "1000",
                    "--units", "m/s2",
                ],
                expect_ok=False,
            )
        else:
            run_cli(
                hbme,
                [
                    "fingerprint", "analyze",
                    "--input", str(path),
                ],
                expect_ok=False,
            )
    # Missing required --units must fail.
    run_cli(
        hbme,
        [
            "vibration", "analyze",
            "--input", str(fixtures / "vib_1axis_g.csv"),
            "--sample-rate", "1000",
        ],
        expect_ok=False,
    )
    print(f"Negative CLI checks: PASS ({len(manifest['negative_cases']) + 1} cases)")


def verify_phase2(hbme: Path, fixtures: Path, manifest: dict, workdir: Path) -> None:
    p2 = manifest.get("phase2")
    if not p2:
        return
    f0 = float(p2["curved_f0"])
    bin_width = 1.0 / 64.0

    # 1. Curved whorl validation (excluding core singularity within 72 px).
    whorl_json = workdir / "whorl.json"
    run_cli(hbme, [
        "fingerprint", "analyze",
        "--input", str(fixtures / p2["whorl_file"]),
        "--ppi-x", "500", "--ppi-y", "500",
        "--patch-size", "64", "--patch-step", "32",
        "--manifest", str(fixtures / p2["manifest_fp"]),
        "--json", str(whorl_json),
    ])
    wrep = json.loads(whorl_json.read_text(encoding="utf-8"))
    assert "metadata" in wrep and wrep["metadata"]["subject_id"] == "SYNTH-0001"
    assert "quality" in wrep and wrep["quality"]["mean_gradient_coherence"] > 0.5
    ang_errs_w = []
    freq_errs_w = []
    for p in wrep["patches"]:
        cx = p["x_px"] + 0.5 * p["width_px"] - 160.0
        cy = p["y_px"] + 0.5 * p["height_px"] - 160.0
        if math.hypot(cx, cy) < 72.0 or not p["valid"]:
            continue
        exp_ang = math.degrees(math.atan2(cx, -cy)) % 180.0
        ang_errs_w.append(angular_diff_deg(p["ridge_orientation_deg"], exp_ang))
        freq_errs_w.append(abs(p["ridge_frequency_cycles_per_px"] - f0))
    assert len(ang_errs_w) > 20
    assert float(np.median(ang_errs_w)) <= 3.0, f"Whorl median ang err {np.median(ang_errs_w)}"
    assert float(np.median(freq_errs_w)) <= bin_width, f"Whorl median freq err {np.median(freq_errs_w)}"
    print(f"  Curved whorl: median ang err = {np.median(ang_errs_w):.2f} deg, "
          f"median freq err = {np.median(freq_errs_w):.4f} cyc/px ({len(ang_errs_w)} patches)")

    # 1b. Archimedean spiral whorl validation (analytical wavevector excluding core r < 72 px).
    if "spiral_file" in p2:
        m_arms = float(p2.get("spiral_arms", 1))
        spiral_json = workdir / "spiral.json"
        run_cli(hbme, [
            "fingerprint", "analyze",
            "--input", str(fixtures / p2["spiral_file"]),
            "--ppi-x", "500", "--ppi-y", "500",
            "--patch-size", "64", "--patch-step", "32",
            "--json", str(spiral_json),
        ])
        srep = json.loads(spiral_json.read_text(encoding="utf-8"))
        assert "quality" in srep and srep["quality"]["mean_gradient_coherence"] > 0.5
        ang_errs_s = []
        freq_errs_s = []
        for p in srep["patches"]:
            cx = p["x_px"] + 0.5 * p["width_px"] - 160.0
            cy = p["y_px"] + 0.5 * p["height_px"] - 160.0
            r = math.hypot(cx, cy)
            if r < 72.0 or not p["valid"]:
                continue
            fx = f0 * (cx / r) - (m_arms / (2.0 * math.pi * r * r)) * cy
            fy = f0 * (cy / r) + (m_arms / (2.0 * math.pi * r * r)) * cx
            exp_f = math.hypot(fx, fy)
            exp_ang = math.degrees(math.atan2(fx, -fy)) % 180.0
            ang_errs_s.append(angular_diff_deg(p["ridge_orientation_deg"], exp_ang))
            freq_errs_s.append(abs(p["ridge_frequency_cycles_per_px"] - exp_f))
        assert len(ang_errs_s) > 20
        assert float(np.median(ang_errs_s)) <= 3.0, f"Spiral median ang err {np.median(ang_errs_s)}"
        assert float(np.median(freq_errs_s)) <= bin_width, f"Spiral median freq err {np.median(freq_errs_s)}"
        print(f"  Archimedean spiral: median ang err = {np.median(ang_errs_s):.2f} deg, "
              f"median freq err = {np.median(freq_errs_s):.4f} cyc/px ({len(ang_errs_s)} patches)")

    # 2. Curved Gaussian arch validation.
    arch_json = workdir / "arch.json"
    run_cli(hbme, [
        "fingerprint", "analyze",
        "--input", str(fixtures / p2["arch_file"]),
        "--ppi-x", "500", "--ppi-y", "500",
        "--patch-size", "64", "--patch-step", "32",
        "--json", str(arch_json),
    ])
    arep = json.loads(arch_json.read_text(encoding="utf-8"))
    amp = float(p2["arch_amp"])
    sigma = float(p2["arch_sigma"])
    ang_errs_a = []
    freq_errs_a = []
    for p in arep["patches"]:
        if not p["valid"]:
            continue
        cx = p["x_px"] + 0.5 * p["width_px"]
        # d(y - A*exp(-dx^2/(2*s^2)))/dx = A * dx/s^2 * exp(-dx^2/(2*s^2))
        dx = cx - 160.0
        dy_curve = amp * (dx / (sigma ** 2)) * math.exp(-(dx ** 2) / (2.0 * sigma ** 2))
        fx = f0 * dy_curve
        fy = f0
        exp_f = math.hypot(fx, fy)
        exp_ang = math.degrees(math.atan2(fx, -fy)) % 180.0
        ang_errs_a.append(angular_diff_deg(p["ridge_orientation_deg"], exp_ang))
        freq_errs_a.append(abs(p["ridge_frequency_cycles_per_px"] - exp_f))
    assert float(np.median(ang_errs_a)) <= 3.0, f"Arch median ang err {np.median(ang_errs_a)}"
    assert float(np.median(freq_errs_a)) <= bin_width, f"Arch median freq err {np.median(freq_errs_a)}"
    print(f"  Curved arch:  median ang err = {np.median(ang_errs_a):.2f} deg, "
          f"median freq err = {np.median(freq_errs_a):.4f} cyc/px ({len(ang_errs_a)} patches)")

    # 3. Degraded fingerprint quality check -> REJECT.
    clip_fp_json = workdir / "fp_clip.json"
    run_cli(hbme, [
        "fingerprint", "analyze",
        "--input", str(fixtures / p2["clipped_fp_file"]),
        "--json", str(clip_fp_json),
    ])
    crep = json.loads(clip_fp_json.read_text(encoding="utf-8"))
    assert crep["quality"]["grade"] == "REJECT"

    # 4. Vibration manifest + degraded quality check -> REJECT.
    vib_man_json = workdir / "vib_man.json"
    run_cli(hbme, [
        "vibration", "analyze",
        "--input", str(fixtures / "vib_3axis_m_s2.csv"),
        "--sample-rate", "1000", "--units", "m/s2",
        "--channels", "ax,ay,az", "--segment-length", "1024",
        "--manifest", str(fixtures / p2["manifest_vib"]),
        "--json", str(vib_man_json),
    ])
    vmrep = json.loads(vib_man_json.read_text(encoding="utf-8"))
    assert vmrep["metadata"]["mounting_method"] == "stud_mount_iso5348"
    assert vmrep["quality"]["worst_grade"] == "PASS"

    # Invalid anti-alias Nyquist manifest rejected.
    run_cli(hbme, [
        "vibration", "analyze",
        "--input", str(fixtures / "vib_3axis_m_s2.csv"),
        "--sample-rate", "1000", "--units", "m/s2",
        "--manifest", str(fixtures / p2["manifest_bad_nyquist"]),
    ], expect_ok=False)

    vib_deg_json = workdir / "vib_deg.json"
    run_cli(hbme, [
        "vibration", "analyze",
        "--input", str(fixtures / p2["clipped_vib_file"]),
        "--sample-rate", "1000", "--units", "m/s2",
        "--full-scale", "10.0",
        "--json", str(vib_deg_json),
    ])
    vdrep = json.loads(vib_deg_json.read_text(encoding="utf-8"))
    assert vdrep["quality"]["worst_grade"] == "REJECT"

    # 5. Static 3-axis accelerometer calibration check.
    cal_ok_proc = run_cli(hbme, [
        "vibration", "calibrate-check",
        "--input", str(fixtures / p2["static_cal_ok_file"]),
        "--sample-rate", "100", "--units", "m/s2",
    ])
    assert json.loads(cal_ok_proc.stdout)["grade"] == "PASS"

    cal_bad_proc = run_cli(hbme, [
        "vibration", "calibrate-check",
        "--input", str(fixtures / p2["static_cal_bad_file"]),
        "--sample-rate", "100", "--units", "m/s2",
    ])
    assert json.loads(cal_bad_proc.stdout)["grade"] == "REJECT"

    # 6. Experiment repeatability & cross-modal comparison CLI.
    fp_r1 = workdir / "fp_r1.json"
    fp_r2 = workdir / "fp_r2.json"
    fp_r3 = workdir / "fp_r3.json"
    for out, src in [
        (fp_r1, "fp_grating_0deg_500ppi.png"),
        (fp_r2, "fp_grating_37deg_500ppi.png"),
        (fp_r3, "fp_grating_90deg_500ppi.png"),
    ]:
        run_cli(hbme, [
            "fingerprint", "analyze",
            "--input", str(fixtures / src),
            "--ppi-x", "500", "--ppi-y", "500",
            "--json", str(out),
        ])
    v_r1 = workdir / "v_r1.json"
    v_r2 = workdir / "v_r2.json"
    v_r3 = workdir / "v_r3.json"
    for out, ch in [(v_r1, "ax"), (v_r2, "ay"), (v_r3, "az")]:
        run_cli(hbme, [
            "vibration", "analyze",
            "--input", str(fixtures / "vib_3axis_m_s2.csv"),
            "--sample-rate", "1000", "--units", "m/s2",
            "--channels", ch, "--segment-length", "1024",
            "--json", str(out),
        ])

    rep_proc = run_cli(hbme, [
        "experiment", "repeatability",
        "--metric", "fp_freq_mm",
        "--inputs", f"{fp_r1},{fp_r2},{fp_r3}",
    ])
    rep_j = json.loads(rep_proc.stdout)
    assert rep_j["unit"] == "cycles/mm" and rep_j["count"] == 3

    cmp_proc = run_cli(hbme, [
        "experiment", "compare",
        "--x-reports", f"{fp_r1},{fp_r2},{fp_r3}", "--x-metric", "fp_freq_mm",
        "--y-reports", f"{v_r1},{v_r2},{v_r3}", "--y-metric", "vib_peak_hz",
    ])
    cmp_j = json.loads(cmp_proc.stdout)
    assert cmp_j["exploratory_only"] is True
    assert cmp_j["causation_implied"] is False
    assert cmp_j["underpowered_warning"] is True
    assert cmp_j["x"]["unit"] == "cycles/mm"
    assert cmp_j["y"]["unit"] == "Hz"

    print("Phase 2 validation checks (curved ridges, quality, manifests, cal-check, experiment): PASS")


def dominant_wav_freq_hz(wav_path: Path) -> float:
    import wave

    with wave.open(str(wav_path), "rb") as wf:
        assert wf.getnchannels() == 1
        assert wf.getsampwidth() == 2
        fs = float(wf.getframerate())
        raw = wf.readframes(wf.getnframes())
    pcm = np.frombuffer(raw, dtype="<i2").astype(np.float64) / 32767.0
    spec = np.abs(np.fft.rfft(pcm))
    freqs = np.fft.rfftfreq(pcm.size, d=1.0 / fs)
    return float(freqs[int(np.argmax(spec))])


def verify_synth(hbme: Path, fixtures: Path, workdir: Path) -> None:
    vib_json = workdir / "synth_src_vib.json"
    run_cli(hbme, [
        "vibration", "analyze",
        "--input", str(fixtures / "vib_3axis_m_s2.csv"),
        "--sample-rate", "1000", "--units", "m/s2",
        "--channels", "ax,ay,az", "--segment-length", "1024",
        "--json", str(vib_json),
    ])
    vib_peak = float(json.loads(vib_json.read_text(encoding="utf-8"))["channels"][0]["dominant_frequency_hz"])

    # Vibration report -> vibration WAV + CSV.
    vib_wav = workdir / "drive_vib.wav"
    vib_csv = workdir / "drive_vib.csv"
    vib_sjson = workdir / "drive_vib.json"
    run_cli(hbme, [
        "synth", "vibration",
        "--from-vib-report", str(vib_json),
        "--duration", "1.5", "--amplitude", "0.5",
        "--wav", str(vib_wav), "--csv", str(vib_csv), "--json", str(vib_sjson),
    ])
    f_vib_wav = dominant_wav_freq_hz(vib_wav)
    assert abs(f_vib_wav - vib_peak) <= 1.0, f"Vib WAV peak {f_vib_wav} != {vib_peak}"
    assert vib_csv.exists() and vib_csv.stat().st_size > 100

    # Vibration report -> sound WAV.
    snd_wav = workdir / "drive_snd.wav"
    run_cli(hbme, [
        "synth", "sound",
        "--from-vib-report", str(vib_json),
        "--duration", "1.5", "--amplitude", "0.5",
        "--wav", str(snd_wav), "--json", str(workdir / "drive_snd.json"),
    ])
    f_snd_wav = dominant_wav_freq_hz(snd_wav)
    assert abs(f_snd_wav - vib_peak) <= 1.0, f"Sound WAV peak {f_snd_wav} != {vib_peak}"

    # Fingerprint report (known PPI) + explicit scan velocity -> sound WAV.
    fp_json = workdir / "synth_src_fp.json"
    run_cli(hbme, [
        "fingerprint", "analyze",
        "--input", str(fixtures / "fp_grating_37deg_500ppi.png"),
        "--ppi-x", "500", "--ppi-y", "500",
        "--json", str(fp_json),
    ])
    fp_cyc_mm = float(json.loads(fp_json.read_text(encoding="utf-8"))["summary"]["median_ridge_frequency_cycles_per_mm"])
    scan_v = 100.0
    expected_fp_hz = fp_cyc_mm * scan_v
    fp_wav = workdir / "fp_sound.wav"
    fp_sjson = workdir / "fp_sound.json"
    run_cli(hbme, [
        "synth", "sound",
        "--from-fp-report", str(fp_json),
        "--scan-velocity-mm-s", str(scan_v),
        "--duration", "1.5", "--amplitude", "0.5",
        "--wav", str(fp_wav), "--json", str(fp_sjson),
    ])
    f_fp_wav = dominant_wav_freq_hz(fp_wav)
    assert abs(f_fp_wav - expected_fp_hz) <= 1.0, f"FP-mapped WAV peak {f_fp_wav} != {expected_fp_hz}"

    # Negative synth safety checks:
    # 1. Fingerprint report without scan velocity must fail.
    run_cli(hbme, ["synth", "sound", "--from-fp-report", str(fp_json)], expect_ok=False)

    # 2. Fingerprint report with unknown PPI must fail.
    fp_noppi = workdir / "synth_src_fp_noppi.json"
    run_cli(hbme, [
        "fingerprint", "analyze",
        "--input", str(fixtures / "fp_unknown_scale.pgm"),
        "--json", str(fp_noppi),
    ])
    run_cli(hbme, [
        "synth", "sound",
        "--from-fp-report", str(fp_noppi),
        "--scan-velocity-mm-s", "100",
    ], expect_ok=False)

    # 3. Amplitude > 0.8 must fail.
    run_cli(hbme, [
        "synth", "sound",
        "--freq-hz", "440",
        "--amplitude", "0.95",
    ], expect_ok=False)

    # 4. Stereo ambient presets: warm-bowl and binaural L/R FFT checks.
    import wave

    wb_wav = workdir / "warm_bowl_432.wav"
    run_cli(hbme, [
        "synth", "sound",
        "--freq-hz", "432", "--preset", "warm-bowl",
        "--duration", "2.0", "--wav", str(wb_wav),
        "--json", str(workdir / "warm_bowl_432.json"),
    ])
    with wave.open(str(wb_wav), "rb") as wf:
        assert wf.getnchannels() == 2 and wf.getsampwidth() == 2
        fs_wb = float(wf.getframerate())
        raw_wb = np.frombuffer(wf.readframes(wf.getnframes()), dtype="<i2").reshape(-1, 2).astype(np.float64) / 32767.0
    peak_wb = float(np.fft.rfftfreq(raw_wb.shape[0], 1.0 / fs_wb)[int(np.argmax(np.abs(np.fft.rfft(raw_wb[:, 0]))))])
    assert abs(peak_wb - 432.0) <= 1.5, f"warm-bowl peak {peak_wb} != 432 Hz"

    bin_wav = workdir / "binaural_432.wav"
    run_cli(hbme, [
        "synth", "sound",
        "--freq-hz", "432", "--preset", "binaural", "--beat-hz", "4.0",
        "--duration", "2.0", "--wav", str(bin_wav),
        "--json", str(workdir / "binaural_432.json"),
    ])
    with wave.open(str(bin_wav), "rb") as wf:
        assert wf.getnchannels() == 2 and wf.getsampwidth() == 2
        fs_b = float(wf.getframerate())
        raw_b = np.frombuffer(wf.readframes(wf.getnframes()), dtype="<i2").reshape(-1, 2).astype(np.float64) / 32767.0
    freqs_b = np.fft.rfftfreq(raw_b.shape[0], 1.0 / fs_b)
    peak_l = float(freqs_b[int(np.argmax(np.abs(np.fft.rfft(raw_b[:, 0]))))])
    peak_r = float(freqs_b[int(np.argmax(np.abs(np.fft.rfft(raw_b[:, 1]))))])
    assert abs(peak_l - 430.0) <= 1.0, f"binaural L peak {peak_l} != 430 Hz"
    assert abs(peak_r - 434.0) <= 1.0, f"binaural R peak {peak_r} != 434 Hz"

    tan_wav = workdir / "tanpura_136_1.wav"
    run_cli(hbme, [
        "synth", "sound",
        "--freq-hz", "136.1", "--preset", "tanpura-drone",
        "--duration", "2.0", "--wav", str(tan_wav),
        "--json", str(workdir / "tanpura_136_1.json"),
    ])
    with wave.open(str(tan_wav), "rb") as wf:
        assert wf.getnchannels() == 2 and wf.getsampwidth() == 2
        fs_t = float(wf.getframerate())
        raw_t = np.frombuffer(wf.readframes(wf.getnframes()), dtype="<i2").reshape(-1, 2).astype(np.float64) / 32767.0
    peak_t = float(np.fft.rfftfreq(raw_t.shape[0], 1.0 / fs_t)[int(np.argmax(np.abs(np.fft.rfft(raw_t[:, 0]))))])
    assert abs(peak_t - 136.1) <= 1.5, f"tanpura-drone peak {peak_t} != 136.1 Hz"

    print(f"Synthesis WAV FFT cross-validation: PASS "
          f"(vib_wav={f_vib_wav:.2f} Hz, snd_wav={f_snd_wav:.2f} Hz, fp_wav={f_fp_wav:.2f} Hz, "
          f"warm_bowl={peak_wb:.2f} Hz, binaural L/R={peak_l:.2f}/{peak_r:.2f} Hz, "
          f"tanpura={peak_t:.2f} Hz)")


def verify_tactile_sim(hbme: Path, fixtures: Path, workdir: Path) -> None:
    tools_dir = str(Path(__file__).resolve().parent)
    if tools_dir not in sys.path:
        sys.path.insert(0, tools_dir)
    from tactile_sim import simulate_tactile_slide

    def run_sim_case(name: str, img_name: str, angle_deg: float, velocity_mm_s: float) -> tuple[float, float]:
        csv_path = workdir / f"tactile_{name}.csv"
        json_path = workdir / f"tactile_{name}.json"
        meta = simulate_tactile_slide(
            image_path=fixtures / img_name,
            out_csv=csv_path,
            ppi_x=500.0,
            ppi_y=500.0,
            velocity_mm_s=velocity_mm_s,
            angle_deg=angle_deg,
            offset_frac=0.0,
            sample_rate_hz=2000.0,
        )
        assert meta["simulated"] is True
        run_cli(hbme, [
            "vibration", "analyze",
            "--input", str(csv_path),
            "--sample-rate", f"{meta['sample_rate_hz']:.6g}",
            "--units", "m/s2",
            "--channels", "ax",
            "--segment-length", str(meta["recommended_segment_length"]),
            "--detrend", "mean",
            "--json", str(json_path),
        ])
        rep = json.loads(json_path.read_text(encoding="utf-8"))
        peak = float(rep["channels"][0]["dominant_frequency_hz"])
        df = float(rep["summary"]["frequency_resolution_hz"])
        return peak, df

    # 1. Vertical ridges (90 deg, 0.15 cyc/px @ 500 PPI = 2.952756 cyc/mm), horizontal scan @ 80 mm/s.
    f_mm_90 = 0.15 * (500.0 / 25.4)
    exp1 = f_mm_90 * 80.0
    p1, df1 = run_sim_case("grating_0deg", "fp_grating_90deg_500ppi.png", angle_deg=0.0, velocity_mm_s=80.0)
    assert abs(p1 - exp1) <= df1, f"Tactile grating 0deg peak {p1:.2f} != {exp1:.2f} (df={df1:.2f})"

    # 2. Same grating at oblique 30 deg scan @ 80 mm/s -> sin(|90 - 30|) = sin(60 deg).
    exp2 = f_mm_90 * 80.0 * math.sin(math.radians(60.0))
    p2, df2 = run_sim_case("grating_30deg", "fp_grating_90deg_500ppi.png", angle_deg=30.0, velocity_mm_s=80.0)
    assert abs(p2 - exp2) <= df2, f"Tactile grating 30deg peak {p2:.2f} != {exp2:.2f} (df={df2:.2f})"

    # 3. Archimedean spiral (0.115 cyc/px @ 500 PPI = 2.26378 cyc/mm), horizontal scan @ 60 mm/s.
    exp3 = 0.115 * (500.0 / 25.4) * 60.0
    p3, df3 = run_sim_case("spiral_0deg", "fp_archimedean_spiral_500ppi.png", angle_deg=0.0, velocity_mm_s=60.0)
    assert abs(p3 - exp3) <= max(df3, 10.0), f"Tactile spiral peak {p3:.2f} != {exp3:.2f} (df={df3:.2f})"

    # 3b. Explicit pixel endpoints on vertical grating (horizontal line y=96, x=16..176 @ 80 mm/s).
    ep_csv = workdir / "tactile_endpoints.csv"
    ep_json = workdir / "tactile_endpoints.json"
    ep_meta = simulate_tactile_slide(
        image_path=fixtures / "fp_grating_90deg_500ppi.png",
        out_csv=ep_csv,
        ppi_x=500.0,
        ppi_y=500.0,
        velocity_mm_s=80.0,
        line_endpoints_px=((16.0, 96.0), (176.0, 96.0)),
        sample_rate_hz=2000.0,
    )
    assert ep_meta["simulated"] is True
    assert ep_meta["line_start_px"] == (16.0, 96.0) and ep_meta["line_end_px"] == (176.0, 96.0)
    run_cli(hbme, [
        "vibration", "analyze",
        "--input", str(ep_csv),
        "--sample-rate", f"{ep_meta['sample_rate_hz']:.6g}",
        "--units", "m/s2",
        "--channels", "ax",
        "--segment-length", str(ep_meta["recommended_segment_length"]),
        "--detrend", "mean",
        "--json", str(ep_json),
    ])
    ep_rep = json.loads(ep_json.read_text(encoding="utf-8"))
    p_ep = float(ep_rep["channels"][0]["dominant_frequency_hz"])
    df_ep = float(ep_rep["summary"]["frequency_resolution_hz"])
    assert abs(p_ep - exp1) <= df_ep, f"Tactile explicit endpoints peak {p_ep:.2f} != {exp1:.2f} (df={df_ep:.2f})"

    # 3c. Noisy grating (52 deg, 0.13 cyc/px @ 500 PPI), horizontal scan @ 80 mm/s.
    f_mm_52 = 0.13 * (500.0 / 25.4)
    exp_noisy = f_mm_52 * 80.0 * math.sin(math.radians(52.0))
    p_n, df_n = run_sim_case("noisy_52deg", "fp_noisy_52deg.png", angle_deg=0.0, velocity_mm_s=80.0)
    assert abs(p_n - exp_noisy) <= df_n, f"Tactile noisy 52deg peak {p_n:.2f} != {exp_noisy:.2f} (df={df_n:.2f})"

    # 4. Negative check: unknown/invalid PPI must raise ValueError.
    try:
        simulate_tactile_slide(
            image_path=fixtures / "fp_grating_90deg_500ppi.png",
            out_csv=workdir / "should_not_exist.csv",
            ppi_x=0.0,
            ppi_y=500.0,
        )
    except ValueError:
        pass
    else:
        raise AssertionError("simulate_tactile_slide accepted invalid ppi_x=0.0")

    print(f"Tactile sliding-finger simulation: PASS "
          f"(grating_0={p1:.2f}/{exp1:.2f} Hz, grating_30={p2:.2f}/{exp2:.2f} Hz, "
          f"spiral_0={p3:.2f}/{exp3:.2f} Hz)")


def main() -> None:
    parser = argparse.ArgumentParser(description="Cross-validate HBME CLI against NumPy/SciPy.")
    parser.add_argument("--hbme", type=Path, required=True)
    parser.add_argument("--fixtures", type=Path, default=Path("tests/fixtures/generated"))
    args = parser.parse_args()

    manifest_path = args.fixtures / "fixtures_manifest.json"
    if not manifest_path.exists():
        print(f"Missing manifest: {manifest_path}", file=sys.stderr)
        sys.exit(2)
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))

    info_proc = run_cli(args.hbme, ["info"])
    check_scope_text(info_proc.stdout, "hbme info")

    with tempfile.TemporaryDirectory(prefix="hbme_verify_") as tmp:
        workdir = Path(tmp)
        verify_fingerprints(args.hbme, args.fixtures, manifest, workdir)
        verify_vibrations(args.hbme, args.fixtures, manifest, workdir)
        verify_phase2(args.hbme, args.fixtures, manifest, workdir)
        verify_tactile_sim(args.hbme, args.fixtures, workdir)
        verify_synth(args.hbme, args.fixtures, workdir)
    verify_negative_cases(args.hbme, args.fixtures, manifest)

    print("ALL HBME PYTHON CROSS-VALIDATION CHECKS PASSED.")


if __name__ == "__main__":
    main()
