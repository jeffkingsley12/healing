#!/usr/bin/env python3
"""USB Phone Companion bridge for HBME Workstation.

Serves a 3-mode mobile web page over localhost (forwarded to an attached
Android phone via `adb reverse tcp:<port> tcp:<port>` so Chrome treats it as a
secure context with zero certificate warnings):
  1. Mic   -> 3 s raw PCM WAV upload for vocal pitch detection
  2. Camera -> rear-camera fingertip capture for spatial ridge analysis
  3. Accel -> 5 s 3-axis DeviceMotionEvent capture (resampled explicitly to a
              uniform CSV grid) for Welch PSD vibration analysis
"""

from __future__ import annotations

import json
import shutil
import socket
import subprocess
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Callable

import numpy as np

MAX_AUDIO_BYTES = 10 * 1024 * 1024   # 10 MiB
MAX_IMAGE_BYTES = 20 * 1024 * 1024   # 20 MiB
MAX_ACCEL_BYTES = 5 * 1024 * 1024    # 5 MiB
MAX_PPG_BYTES = 5 * 1024 * 1024      # 5 MiB

MOBILE_HTML = r"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>HBME Phone Companion</title>
<style>
  body { font-family: system-ui, sans-serif; background: #10151c; color: #eef3f7;
         display: flex; flex-direction: column; align-items: center; min-height: 100vh;
         margin: 0; padding: 16px; box-sizing: border-box; text-align: center; }
  h1 { font-size: 1.35rem; margin: 4px 0 12px; }
  .tabs { display: flex; gap: 5px; width: 100%; max-width: 380px; margin-bottom: 14px; }
  .tab { flex: 1; padding: 10px 4px; border-radius: 10px; border: 0; font-size: 0.85rem;
         font-weight: 700; background: #1b2631; color: #9db0c0; cursor: pointer; }
  .tab.active { background: #1f8f7a; color: #fff; }
  .panel { display: none; width: 100%; max-width: 380px; flex-direction: column; align-items: center; }
  .panel.active { display: flex; }
  p { color: #9db0c0; margin: 0 0 14px; line-height: 1.4; font-size: 0.9rem; }
  .row { display: flex; gap: 8px; width: 100%; margin-bottom: 10px; }
  .row label { flex: 1; display: flex; flex-direction: column; font-size: 0.8rem; color: #9db0c0; text-align: left; }
  select { margin-top: 4px; padding: 8px; border-radius: 8px; border: 1px solid #2b3c4b;
           background: #18212b; color: #eef3f7; font-size: 0.92rem; }
  .pacer-box { width: 130px; height: 130px; display: flex; align-items: center; justify-content: center;
               margin: 6px 0 8px; position: relative; }
  .pacer-ring { width: 46px; height: 46px; border-radius: 50%;
                background: radial-gradient(circle, #5ef2c4 0%, #1f8f7a 75%);
                opacity: 0.85; transition: transform 0.08s linear; }
  .pacer-lbl { position: absolute; font-weight: 700; font-size: 0.85rem; color: #eef3f7;
               text-shadow: 0 1px 4px #000; pointer-events: none; }
  #ppgCanvas { width: 100%; height: 68px; border-radius: 10px; background: #141c24;
               border: 1px solid #243340; margin-bottom: 10px; }
  .ppg-info { font-size: 0.82rem; color: #8ea1b0; margin-bottom: 8px; }
  button.act, label.btn { display: inline-block; width: 100%; padding: 16px 18px;
         border-radius: 14px; border: 0; font-size: 1.05rem; font-weight: 700; cursor: pointer;
         background: #1f8f7a; color: #fff; box-sizing: border-box; margin-bottom: 10px; }
  button.act:disabled { background: #3b5360; cursor: wait; }
  button.sec, label.btn.sec { background: #263542; font-size: 0.94rem; font-weight: 600; }
  input[type=file] { display: none; }
  .camwrap { position: relative; width: 100%; max-width: 340px; border-radius: 12px; overflow: hidden;
             background: #000; margin-bottom: 10px; display: none; }
  .camwrap video { width: 100%; display: block; }
  .guide { position: absolute; left: 22%; top: 18%; width: 56%; height: 64%;
           border: 2px dashed #5ef2c4; border-radius: 40% 40% 35% 35%; pointer-events: none; }
  .toggle { display: flex; align-items: center; gap: 8px; font-size: 0.9rem; color: #cddae5;
            margin-bottom: 12px; }
  .card { width: 100%; max-width: 360px; background: #18212b; border-radius: 12px;
          padding: 14px; margin-top: 8px; box-sizing: border-box; }
  .big { font-size: 1.9rem; font-weight: 800; color: #5ef2c4; margin: 4px 0; }
  .err { color: #ff8e8e; }
  .small { font-size: 0.84rem; color: #8ea1b0; line-height: 1.4; }
</style>
</head>
<body>
  <h1>HBME Phone Companion</h1>
  <div class="tabs">
    <button class="tab active" data-tab="mic">&#127908; Mic</button>
    <button class="tab" data-tab="cam">&#128247; Camera</button>
    <button class="tab" data-tab="acc">&#128243; Accel</button>
    <button class="tab" data-tab="ppg">&#10084;&#65039; Pulse</button>
  </div>

  <!-- MIC PANEL -->
  <div class="panel active" id="panel-mic">
    <p>Hold your phone close and hum steadily (&ldquo;mmm&rdquo; or &ldquo;aah&rdquo;) for 3 seconds to tune HBME to your voice.</p>
    <button class="act" id="recBtn" type="button">&#127908; Record 3 s from Phone Mic</button>
    <label class="btn sec" for="fileIn">&#128193; Or Record / Upload Audio File</label>
    <input id="fileIn" type="file" accept="audio/*" capture="microphone">
  </div>

  <!-- CAMERA PANEL -->
  <div class="panel" id="panel-cam">
    <p>Capture a sharp close-up photo of your fingertip (good lighting, optional ruler beside finger for PPI). Raw hardware fingerprint sensors are locked by Android TEE.</p>
    <label class="btn" for="camFile">&#128247; Snap Sharp Photo (Native Camera)</label>
    <input id="camFile" type="file" accept="image/*" capture="environment">
    <button class="act sec" id="liveCamBtn" type="button">&#127909; Open Live Framing Guide</button>
    <div class="camwrap" id="camWrap">
      <video id="camVideo" autoplay playsinline muted></video>
      <div class="guide"></div>
    </div>
    <button class="act" id="snapBtn" type="button" style="display:none">&#9898; Capture &amp; Analyze</button>
    <button class="act sec" id="torchBtn" type="button" style="display:none">&#128294; Toggle Flash</button>
  </div>

  <!-- ACCEL PANEL -->
  <div class="panel" id="panel-acc">
    <p>Measure 5 seconds of 3-axis mechanical vibration (m/s&sup2;) and send it straight to HBME&rsquo;s Welch PSD analyzer.</p>
    <label class="toggle"><input type="checkbox" id="inclGrav"> Include gravity (use for static calibration check)</label>
    <button class="act" id="accBtn" type="button">&#128243; Record 5 s (3-Axis m/s&sup2;)</button>
  </div>

  <!-- PULSE / HRV PANEL -->
  <div class="panel" id="panel-ppg">
    <p>Rest your fingertip <b>gently</b> over the rear camera lens + flash LED (do not press hard). Follow the breathing circle to measure your HRV resonance response. Not a medical ECG.</p>
    <div class="row">
      <label>Breathing Rate
        <select id="ppgBreath">
          <option value="6.5">6.5 bpm (0.108 Hz)</option>
          <option value="6.0">6.0 bpm (0.100 Hz)</option>
          <option value="5.5" selected>5.5 bpm (0.092 Hz)</option>
          <option value="5.0">5.0 bpm (0.083 Hz)</option>
          <option value="4.5">4.5 bpm (0.075 Hz)</option>
          <option value="0">Free breathing</option>
        </select>
      </label>
      <label>Duration
        <select id="ppgDur">
          <option value="30">30 s (Quick)</option>
          <option value="60" selected>60 s (Trial)</option>
        </select>
      </label>
    </div>
    <div class="pacer-box">
      <div class="pacer-ring" id="pacerRing"></div>
      <div class="pacer-lbl" id="pacerLbl">Ready</div>
    </div>
    <canvas id="ppgCanvas" width="340" height="68"></canvas>
    <div class="ppg-info" id="ppgInfo">Finger contact: waiting</div>
    <button class="act" id="ppgBtn" type="button">&#10084;&#65039; Start Pulse &amp; HRV</button>
    <button class="act sec" id="ppgStopBtn" type="button" style="display:none">&#9632; Stop</button>
  </div>

  <div class="card">
    <div id="statusText">Ready</div>
    <div class="big" id="bigOut"></div>
    <div class="small" id="metaOut"></div>
  </div>

<script>
const statusText = document.getElementById('statusText');
const bigOut = document.getElementById('bigOut');
const metaOut = document.getElementById('metaOut');
function setStatus(txt, big = '', meta = '', isErr = false) {
  statusText.className = isErr ? 'err' : '';
  statusText.textContent = txt;
  bigOut.textContent = big;
  metaOut.textContent = meta;
}

// Tabs
document.querySelectorAll('.tab').forEach(btn => {
  btn.addEventListener('click', () => {
    if (typeof stopPpgCapture === 'function') stopPpgCapture(false);
    document.querySelectorAll('.tab').forEach(b => b.classList.remove('active'));
    document.querySelectorAll('.panel').forEach(p => p.classList.remove('active'));
    btn.classList.add('active');
    document.getElementById('panel-' + btn.dataset.tab).classList.add('active');
  });
});

// ---- MIC ----
const recBtn = document.getElementById('recBtn');
const fileIn = document.getElementById('fileIn');
function encodeWavMono16(chunks, sampleRate) {
  let total = 0; for (const c of chunks) total += c.length;
  const buf = new ArrayBuffer(44 + total * 2);
  const v = new DataView(buf);
  const ws = (o, s) => { for (let i = 0; i < s.length; i++) v.setUint8(o + i, s.charCodeAt(i)); };
  ws(0, 'RIFF'); v.setUint32(4, 36 + total * 2, true); ws(8, 'WAVE'); ws(12, 'fmt ');
  v.setUint32(16, 16, true); v.setUint16(20, 1, true); v.setUint16(22, 1, true);
  v.setUint32(24, sampleRate, true); v.setUint32(28, sampleRate * 2, true);
  v.setUint16(32, 2, true); v.setUint16(34, 16, true); ws(36, 'data'); v.setUint32(40, total * 2, true);
  let off = 44;
  for (const c of chunks) for (let i = 0; i < c.length; i++, off += 2) {
    const s = Math.max(-1, Math.min(1, c[i]));
    v.setInt16(off, s < 0 ? s * 32768 : s * 32767, true);
  }
  return new Blob([buf], { type: 'audio/wav' });
}
async function uploadAudio(blob, ct) {
  setStatus('Analyzing voice on PC...');
  const r = await fetch('/upload', { method: 'POST', headers: { 'Content-Type': ct || 'audio/wav' }, body: blob });
  const d = await r.json();
  if (!r.ok || !d.ok) return setStatus(d.error || 'Upload failed', '', '', true);
  setStatus('Sent voice pitch to HBME!', Number(d.frequency_hz).toFixed(1) + ' Hz', 'Confidence: ' + Number(d.confidence).toFixed(2));
}
recBtn.addEventListener('click', async () => {
  if (!navigator.mediaDevices || !navigator.mediaDevices.getUserMedia)
    return setStatus('Direct mic API unavailable — use Upload Audio File.', '', '', true);
  recBtn.disabled = true;
  let stream, ctx, proc, src;
  try {
    stream = await navigator.mediaDevices.getUserMedia({ audio: { echoCancellation: false, noiseSuppression: false, autoGainControl: false } });
    ctx = new (window.AudioContext || window.webkitAudioContext)();
    src = ctx.createMediaStreamSource(stream);
    proc = ctx.createScriptProcessor(4096, 1, 1);
    const chunks = [];
    proc.onaudioprocess = e => chunks.push(new Float32Array(e.inputBuffer.getChannelData(0)));
    src.connect(proc); proc.connect(ctx.destination);
    for (let s = 3; s >= 1; s--) { setStatus('Recording... hum steadily (' + s + ' s left)'); await new Promise(r => setTimeout(r, 1000)); }
    proc.disconnect(); src.disconnect(); stream.getTracks().forEach(t => t.stop());
    const sr = ctx.sampleRate; await ctx.close();
    await uploadAudio(encodeWavMono16(chunks, sr), 'audio/wav');
  } catch (e) {
    if (stream) stream.getTracks().forEach(t => t.stop());
    if (ctx && ctx.state !== 'closed') ctx.close().catch(() => {});
    setStatus('Mic error: ' + (e.message || e), '', '', true);
  } finally { recBtn.disabled = false; }
});
fileIn.addEventListener('change', async () => {
  const f = fileIn.files && fileIn.files[0]; if (!f) return;
  recBtn.disabled = true;
  try { await uploadAudio(f, f.type || 'application/octet-stream'); }
  catch (e) { setStatus('Upload error: ' + (e.message || e), '', '', true); }
  finally { recBtn.disabled = false; fileIn.value = ''; }
});

// ---- CAMERA ----
const camFile = document.getElementById('camFile');
const liveCamBtn = document.getElementById('liveCamBtn');
const camWrap = document.getElementById('camWrap');
const camVideo = document.getElementById('camVideo');
const snapBtn = document.getElementById('snapBtn');
const torchBtn = document.getElementById('torchBtn');
let camStream = null, torchOn = false;

async function uploadImage(blob, ct) {
  setStatus('Analyzing fingertip image on PC...');
  const r = await fetch('/upload-image', { method: 'POST', headers: { 'Content-Type': ct || 'image/jpeg' }, body: blob });
  const d = await r.json();
  if (!r.ok || !d.ok) return setStatus(d.error || 'Image analysis failed', '', '', true);
  setStatus('Sent to HBME Fingerprint tab!',
    Number(d.median_cycles_per_px).toFixed(4) + ' cyc/px',
    'Valid: ' + d.valid_patch_count + '/' + d.patch_count + ' · Quality: ' + d.quality_grade);
}
camFile.addEventListener('change', async () => {
  const f = camFile.files && camFile.files[0]; if (!f) return;
  try { await uploadImage(f, f.type || 'image/jpeg'); }
  catch (e) { setStatus('Camera upload error: ' + (e.message || e), '', '', true); }
  finally { camFile.value = ''; }
});
liveCamBtn.addEventListener('click', async () => {
  if (camStream) {
    camStream.getTracks().forEach(t => t.stop()); camStream = null;
    camWrap.style.display = 'none'; snapBtn.style.display = 'none'; torchBtn.style.display = 'none';
    liveCamBtn.textContent = '🎥 Open Live Framing Guide';
    return;
  }
  try {
    camStream = await navigator.mediaDevices.getUserMedia({ video: { facingMode: { ideal: 'environment' }, width: { ideal: 1920 }, height: { ideal: 1080 } }, audio: false });
    camVideo.srcObject = camStream;
    camWrap.style.display = 'block'; snapBtn.style.display = 'block'; torchBtn.style.display = 'block';
    liveCamBtn.textContent = 'Close Live Camera';
    setStatus('Frame fingertip inside the dashed outline');
  } catch (e) {
    setStatus('Live camera error: ' + (e.message || e) + ' — use Snap Sharp Photo above.', '', '', true);
  }
});
torchBtn.addEventListener('click', async () => {
  if (!camStream) return;
  const track = camStream.getVideoTracks()[0];
  try { torchOn = !torchOn; await track.applyConstraints({ advanced: [{ torch: torchOn }] }); }
  catch (e) { setStatus('Torch not supported on this browser/camera.', '', '', true); }
});
snapBtn.addEventListener('click', async () => {
  if (!camStream || !camVideo.videoWidth) return;
  const canvas = document.createElement('canvas');
  canvas.width = camVideo.videoWidth; canvas.height = camVideo.videoHeight;
  canvas.getContext('2d').drawImage(camVideo, 0, 0);
  snapBtn.disabled = true;
  canvas.toBlob(async blob => {
    try { await uploadImage(blob, 'image/jpeg'); }
    catch (e) { setStatus('Capture error: ' + (e.message || e), '', '', true); }
    finally { snapBtn.disabled = false; }
  }, 'image/jpeg', 0.95);
});

// ---- ACCELEROMETER ----
const accBtn = document.getElementById('accBtn');
const inclGrav = document.getElementById('inclGrav');
accBtn.addEventListener('click', async () => {
  if (typeof DeviceMotionEvent === 'undefined')
    return setStatus('DeviceMotionEvent not supported on this browser.', '', '', true);
  if (typeof DeviceMotionEvent.requestPermission === 'function') {
    const res = await DeviceMotionEvent.requestPermission();
    if (res !== 'granted') return setStatus('Motion permission denied.', '', '', true);
  }
  accBtn.disabled = true;
  const samples = [];
  let usedMode = inclGrav.checked ? 'with_gravity' : 'linear';
  const t0 = performance.now();
  const handler = (e) => {
    let a = inclGrav.checked ? e.accelerationIncludingGravity : e.acceleration;
    if (!a || (a.x === null && a.y === null && a.z === null)) {
      a = e.accelerationIncludingGravity;
      if (!a) return;
      usedMode = 'with_gravity';
    }
    const ax = Number(a.x) || 0, ay = Number(a.y) || 0, az = Number(a.z) || 0;
    samples.push([performance.now() - t0, ax, ay, az]);
  };
  window.addEventListener('devicemotion', handler);
  try {
    for (let s = 5; s >= 1; s--) {
      setStatus('Recording vibration... (' + s + ' s left, ' + samples.length + ' samples)');
      await new Promise(r => setTimeout(r, 1000));
    }
    window.removeEventListener('devicemotion', handler);
    if (samples.length < 32) {
      return setStatus('Too few motion samples (' + samples.length + '). Keep screen awake and try again.', '', '', true);
    }
    setStatus('Uploading ' + samples.length + ' samples to PC...');
    const r = await fetch('/upload-accel', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ mode: usedMode, samples }),
    });
    const d = await r.json();
    if (!r.ok || !d.ok) return setStatus(d.error || 'Accel upload failed', '', '', true);
    const peaks = (d.peaks_hz || []).map(v => Number(v).toFixed(2)).join(' / ');
    setStatus('Sent to HBME Vibration tab!', peaks + ' Hz',
      d.frame_count + ' frames @ ' + d.sample_rate_hz + ' Hz · Quality: ' + d.quality_grade);
  } catch (e) {
    window.removeEventListener('devicemotion', handler);
    setStatus('Accel error: ' + (e.message || e), '', '', true);
  } finally { accBtn.disabled = false; }
});

// ---- PULSE / HRV (REAR CAMERA + FLASH PPG) ----
const ppgBtn = document.getElementById('ppgBtn');
const ppgStopBtn = document.getElementById('ppgStopBtn');
const ppgBreath = document.getElementById('ppgBreath');
const ppgDur = document.getElementById('ppgDur');
const ppgCanvas = document.getElementById('ppgCanvas');
const ppgCtx = ppgCanvas.getContext('2d');
const ppgInfo = document.getElementById('ppgInfo');
const pacerRing = document.getElementById('pacerRing');
const pacerLbl = document.getElementById('pacerLbl');
let ppgStream = null, ppgRaf = 0, ppgActive = false, ppgSamples = [], ppgT0 = 0;

function drawPpgWave() {
  const w = ppgCanvas.width, h = ppgCanvas.height;
  ppgCtx.clearRect(0, 0, w, h);
  if (ppgSamples.length < 4) return;
  const tNow = ppgSamples[ppgSamples.length - 1][0];
  const recent = ppgSamples.filter(s => s[0] >= tNow - 5000);
  if (recent.length < 4) return;
  let lo = Infinity, hi = -Infinity;
  for (const s of recent) { if (s[1] < lo) lo = s[1]; if (s[1] > hi) hi = s[1]; }
  const span = Math.max(hi - lo, 1e-3);
  ppgCtx.strokeStyle = '#5ef2c4';
  ppgCtx.lineWidth = 2;
  ppgCtx.beginPath();
  for (let i = 0; i < recent.length; i++) {
    const x = (i / (recent.length - 1)) * w;
    // Invert so systolic pulse points up.
    const y = ((recent[i][1] - lo) / span) * (h - 10) + 5;
    if (i === 0) ppgCtx.moveTo(x, y); else ppgCtx.lineTo(x, y);
  }
  ppgCtx.stroke();
}

function stopPpgCapture(uploadAfter) {
  if (!ppgActive) return;
  ppgActive = false;
  if (ppgRaf) { cancelAnimationFrame(ppgRaf); ppgRaf = 0; }
  if (ppgStream) {
    try {
      const tr = ppgStream.getVideoTracks()[0];
      if (tr) tr.applyConstraints({ advanced: [{ torch: false }] }).catch(() => {});
    } catch (_) {}
    ppgStream.getTracks().forEach(t => t.stop());
    ppgStream = null;
  }
  ppgBtn.style.display = 'block';
  ppgBtn.disabled = false;
  ppgStopBtn.style.display = 'none';
  pacerRing.style.transform = 'scale(1)';
  pacerLbl.textContent = uploadAfter ? 'Analyzing…' : 'Ready';
  if (uploadAfter) uploadPpg();
}

async function uploadPpg() {
  if (ppgSamples.length < 120) {
    return setStatus('Too few PPG frames (' + ppgSamples.length + '). Keep screen awake for full trial.', '', '', true);
  }
  setStatus('Analyzing pulse & HRV on PC (' + ppgSamples.length + ' frames)…');
  try {
    const r = await fetch('/upload-ppg', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({
        breath_rate_bpm: Number(ppgBreath.value) || 0,
        samples: ppgSamples,
      }),
    });
    const d = await r.json();
    if (!r.ok || !d.ok) return setStatus(d.error || 'PPG analysis failed', '', '', true);
    setStatus('Sent Pulse & HRV to HBME!',
      Number(d.mean_hr_bpm).toFixed(1) + ' bpm',
      'RMSSD: ' + Number(d.rmssd_ms).toFixed(0) + ' ms · Peak: ' +
      Number(d.peak_hrv_freq_hz).toFixed(3) + ' Hz (' + Number(d.peak_hrv_bpm).toFixed(1) + ' bpm) · ' +
      'Coh: ' + Number(d.resonance_coherence).toFixed(2) + ' · Quality: ' + d.quality_grade);
    pacerLbl.textContent = 'Done';
  } catch (e) {
    setStatus('PPG upload error: ' + (e.message || e), '', '', true);
  }
}

ppgStopBtn.addEventListener('click', () => stopPpgCapture(ppgSamples.length >= 180));

ppgBtn.addEventListener('click', async () => {
  if (!navigator.mediaDevices || !navigator.mediaDevices.getUserMedia)
    return setStatus('Camera API unavailable in this browser.', '', '', true);
  ppgBtn.disabled = true;
  try {
    ppgStream = await navigator.mediaDevices.getUserMedia({
      video: { facingMode: { ideal: 'environment' }, width: { ideal: 320 }, height: { ideal: 240 }, frameRate: { ideal: 30 } },
      audio: false,
    });
    const track = ppgStream.getVideoTracks()[0];
    try { await track.applyConstraints({ advanced: [{ torch: true }] }); }
    catch (_) { ppgInfo.textContent = 'Torch unavailable — use strong ambient light'; }

    const vid = document.createElement('video');
    vid.muted = true; vid.playsInline = true; vid.srcObject = ppgStream;
    await vid.play();
    const samp = document.createElement('canvas');
    samp.width = 64; samp.height = 64;
    const sctx = samp.getContext('2d', { willReadFrequently: true });

    const durMs = Number(ppgDur.value) * 1000;
    const bpm = Number(ppgBreath.value) || 0;
    ppgSamples = [];
    ppgT0 = performance.now();
    ppgActive = true;
    ppgBtn.style.display = 'none';
    ppgStopBtn.style.display = 'block';
    setStatus('Hold fingertip gently over camera + flash…');

    const tick = () => {
      if (!ppgActive) return;
      const now = performance.now() - ppgT0;
      if (vid.videoWidth > 0 && vid.videoHeight > 0) {
        const cw = Math.min(vid.videoWidth, vid.videoHeight) * 0.5;
        const sx = (vid.videoWidth - cw) * 0.5;
        const sy = (vid.videoHeight - cw) * 0.5;
        sctx.drawImage(vid, sx, sy, cw, cw, 0, 0, 64, 64);
        const data = sctx.getImageData(0, 0, 64, 64).data;
        let rSum = 0, gSum = 0;
        const nPx = 64 * 64;
        for (let i = 0; i < data.length; i += 4) { rSum += data[i]; gSum += data[i + 1]; }
        const rMean = rSum / nPx, gMean = gSum / nPx;
        ppgSamples.push([now, rMean, gMean]);
        const contact = rMean > 100 && rMean > 1.3 * Math.max(gMean, 1);
        const rem = Math.max(0, Math.ceil((durMs - now) / 1000));
        ppgInfo.textContent = (contact ? 'Finger contact: GOOD' : 'Cover camera + flash gently') +
          ' (R=' + rMean.toFixed(0) + ') · ' + rem + ' s left';
      }
      // Update breathing pacer circle.
      if (bpm > 0) {
        const fB = bpm / 60.0;
        const phase = 2 * Math.PI * fB * (now / 1000.0);
        const swell = 0.5 * (1 - Math.cos(phase));
        const scale = 0.85 + 1.45 * swell;
        pacerRing.style.transform = 'scale(' + scale.toFixed(3) + ')';
        pacerLbl.textContent = Math.sin(phase) >= 0 ? 'Inhale' : 'Exhale';
      } else {
        pacerLbl.textContent = 'Breathe';
      }
      drawPpgWave();
      if (now >= durMs) {
        stopPpgCapture(true);
        return;
      }
      ppgRaf = requestAnimationFrame(tick);
    };
    ppgRaf = requestAnimationFrame(tick);
  } catch (e) {
    stopPpgCapture(false);
    setStatus('Pulse camera error: ' + (e.message || e), '', '', true);
  }
});
</script>
</body>
</html>
"""


def get_lan_ip() -> str:
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.connect(("8.8.8.8", 80))
            return s.getsockname()[0]
    except OSError:
        return "127.0.0.1"


def list_adb_devices() -> list[str]:
    if not shutil.which("adb"):
        return []
    proc = subprocess.run(["adb", "devices"], text=True, capture_output=True, check=False)
    if proc.returncode != 0:
        return []
    devices: list[str] = []
    for line in proc.stdout.splitlines()[1:]:
        parts = line.strip().split()
        if len(parts) >= 2 and parts[1] == "device":
            devices.append(parts[0])
    return devices


def setup_adb_phone_mic(port: int, open_browser: bool = True) -> dict[str, object]:
    """Forward tcp:<port> from an attached Android phone to this PC via adb."""
    lan_url = f"http://{get_lan_ip()}:{port}"
    local_url = f"http://localhost:{port}"
    devices = list_adb_devices()
    if not devices:
        return {
            "adb_ok": False,
            "serial": None,
            "phone_url": lan_url,
            "lan_url": lan_url,
            "message": "No authorized USB Android device found.",
        }
    serial = devices[0]
    rev = subprocess.run(
        ["adb", "-s", serial, "reverse", f"tcp:{port}", f"tcp:{port}"],
        text=True,
        capture_output=True,
        check=False,
    )
    if rev.returncode != 0:
        return {
            "adb_ok": False,
            "serial": serial,
            "phone_url": lan_url,
            "lan_url": lan_url,
            "message": rev.stderr.strip() or "adb reverse failed",
        }
    if open_browser:
        subprocess.run(
            ["adb", "-s", serial, "shell", "am", "start", "-a", "android.intent.action.VIEW", "-d", local_url],
            text=True,
            capture_output=True,
            check=False,
        )
    return {
        "adb_ok": True,
        "serial": serial,
        "phone_url": local_url,
        "lan_url": lan_url,
        "message": f"Connected to {serial}",
    }


def _convert_to_wav_if_needed(raw_bytes: bytes, raw_path: Path, wav_path: Path) -> Path:
    if raw_bytes[:4] == b"RIFF" and raw_bytes[8:12] == b"WAVE":
        wav_path.write_bytes(raw_bytes)
        return wav_path
    if not shutil.which("ffmpeg"):
        raise RuntimeError("Uploaded audio is not WAV and ffmpeg is not installed.")
    raw_path.write_bytes(raw_bytes)
    proc = subprocess.run(
        ["ffmpeg", "-y", "-loglevel", "error", "-i", str(raw_path), "-ac", "1", "-ar", "16000", "-f", "wav", str(wav_path)],
        text=True,
        capture_output=True,
        check=False,
    )
    if proc.returncode != 0 or not wav_path.exists():
        raise RuntimeError(proc.stderr.strip() or "Failed to decode uploaded audio.")
    return wav_path


def _image_ext_from_content_type(ct: str) -> str:
    low = ct.lower()
    if "png" in low:
        return ".png"
    if "webp" in low:
        return ".webp"
    return ".jpg"


def resample_accel_to_csv(payload: dict[str, object], csv_path: Path) -> tuple[float, int]:
    """Validate and explicitly resample phone DeviceMotion samples to uniform CSV."""
    raw_samples = payload.get("samples")
    if not isinstance(raw_samples, list) or len(raw_samples) < 32:
        raise RuntimeError("Need at least 32 valid accelerometer samples.")
    arr = np.asarray(raw_samples, dtype=np.float64)
    if arr.ndim != 2 or arr.shape[1] != 4:
        raise RuntimeError("Accelerometer samples must have shape [N, 4] (t_ms, ax, ay, az).")
    if not np.all(np.isfinite(arr)):
        raise RuntimeError("Accelerometer data contains NaN/Inf values.")

    t_ms = arr[:, 0] - arr[0, 0]
    # Keep strictly increasing timestamps.
    keep = np.concatenate(([True], np.diff(t_ms) > 0.0))
    t_ms = t_ms[keep]
    xyz = arr[keep, 1:4]
    if t_ms.size < 32:
        raise RuntimeError("Too few strictly monotonic accelerometer timestamps.")

    dts = np.diff(t_ms)
    dt_med_ms = float(np.median(dts))
    if dt_med_ms <= 0.0:
        raise RuntimeError("Invalid accelerometer timestamp interval.")
    fs = float(max(20, min(500, int(round(1000.0 / dt_med_ms)))))
    duration_s = float(t_ms[-1]) / 1000.0
    n_out = int(np.floor(duration_s * fs)) + 1
    if n_out < 32:
        raise RuntimeError("Accelerometer recording too short for Welch PSD.")

    t_src_s = t_ms / 1000.0
    t_uni_s = np.arange(n_out, dtype=np.float64) / fs
    ax = np.interp(t_uni_s, t_src_s, xyz[:, 0])
    ay = np.interp(t_uni_s, t_src_s, xyz[:, 1])
    az = np.interp(t_uni_s, t_src_s, xyz[:, 2])

    with csv_path.open("w", encoding="utf-8") as f:
        f.write("time_s,ax_m_s2,ay_m_s2,az_m_s2\n")
        for i in range(n_out):
            f.write(f"{t_uni_s[i]:.10f},{ax[i]:.8g},{ay[i]:.8g},{az[i]:.8g}\n")

    return fs, n_out


class PhoneMicServer:
    def __init__(
        self,
        workdir: Path,
        on_wav_received: Callable[[Path], tuple[float, float]],
        on_image_received: Callable[[Path], dict[str, object]] | None = None,
        on_accel_received: Callable[[Path, float, int], dict[str, object]] | None = None,
        on_ppg_received: Callable[[dict[str, object]], dict[str, object]] | None = None,
        host: str = "127.0.0.1",
        port: int = 8765,
    ) -> None:
        self.workdir = workdir
        self.on_wav_received = on_wav_received
        self.on_image_received = on_image_received
        self.on_accel_received = on_accel_received
        self.on_ppg_received = on_ppg_received
        self.host = host
        self.requested_port = port
        self.port = port
        self._adb_serial: str | None = None
        self._httpd: ThreadingHTTPServer | None = None
        self._thread: threading.Thread | None = None
        self._counter = 0
        self._lock = threading.Lock()

    @property
    def is_running(self) -> bool:
        return self._httpd is not None and self._thread is not None and self._thread.is_alive()

    def start(self) -> int:
        if self.is_running:
            return self.port
        parent = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, format: str, *args: object) -> None:  # noqa: A002
                return

            def _send_json(self, code: int, payload: dict[str, object]) -> None:
                body = json.dumps(payload).encode("utf-8")
                self.send_response(code)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def _read_body(self, max_bytes: int) -> bytes | None:
                try:
                    length = int(self.headers.get("Content-Length", "0"))
                except ValueError:
                    self._send_json(400, {"ok": False, "error": "Invalid Content-Length"})
                    return None
                if length <= 0 or length > max_bytes:
                    self._send_json(400, {"ok": False, "error": "Invalid upload size"})
                    return None
                return self.rfile.read(length)

            def _next_idx(self) -> int:
                with parent._lock:
                    parent._counter += 1
                    return parent._counter

            def do_GET(self) -> None:  # noqa: N802
                if self.path in {"/", "/index.html"}:
                    body = MOBILE_HTML.encode("utf-8")
                    self.send_response(200)
                    self.send_header("Content-Type", "text/html; charset=utf-8")
                    self.send_header("Content-Length", str(len(body)))
                    self.end_headers()
                    self.wfile.write(body)
                else:
                    self._send_json(404, {"ok": False, "error": "Not found"})

            def do_POST(self) -> None:  # noqa: N802
                if self.path == "/upload":
                    raw = self._read_body(MAX_AUDIO_BYTES)
                    if raw is None:
                        return
                    idx = self._next_idx()
                    raw_path = parent.workdir / f"phone_raw_{idx}.bin"
                    wav_path = parent.workdir / f"phone_mic_{idx}.wav"
                    try:
                        final_wav = _convert_to_wav_if_needed(raw, raw_path, wav_path)
                        f0_hz, conf = parent.on_wav_received(final_wav)
                    except Exception as exc:  # noqa: BLE001
                        self._send_json(400, {"ok": False, "error": str(exc)})
                        return
                    finally:
                        raw_path.unlink(missing_ok=True)
                    self._send_json(200, {"ok": True, "frequency_hz": round(f0_hz, 3), "confidence": round(conf, 4)})
                    return

                if self.path == "/upload-image":
                    if parent.on_image_received is None:
                        self._send_json(501, {"ok": False, "error": "Camera handler not enabled"})
                        return
                    raw = self._read_body(MAX_IMAGE_BYTES)
                    if raw is None:
                        return
                    idx = self._next_idx()
                    ext = _image_ext_from_content_type(self.headers.get("Content-Type", ""))
                    img_path = parent.workdir / f"phone_finger_{idx}{ext}"
                    img_path.write_bytes(raw)
                    try:
                        summary = parent.on_image_received(img_path)
                    except Exception as exc:  # noqa: BLE001
                        self._send_json(400, {"ok": False, "error": str(exc)})
                        return
                    self._send_json(200, {"ok": True, **summary})
                    return

                if self.path == "/upload-accel":
                    if parent.on_accel_received is None:
                        self._send_json(501, {"ok": False, "error": "Accelerometer handler not enabled"})
                        return
                    raw = self._read_body(MAX_ACCEL_BYTES)
                    if raw is None:
                        return
                    idx = self._next_idx()
                    csv_path = parent.workdir / f"phone_accel_{idx}.csv"
                    try:
                        payload = json.loads(raw.decode("utf-8"))
                        fs, frame_count = resample_accel_to_csv(payload, csv_path)
                        summary = parent.on_accel_received(csv_path, fs, frame_count)
                    except Exception as exc:  # noqa: BLE001
                        self._send_json(400, {"ok": False, "error": str(exc)})
                        return
                    self._send_json(200, {"ok": True, "sample_rate_hz": fs, "frame_count": frame_count, **summary})
                    return

                if self.path == "/upload-ppg":
                    if parent.on_ppg_received is None:
                        self._send_json(501, {"ok": False, "error": "PPG handler not enabled"})
                        return
                    raw = self._read_body(MAX_PPG_BYTES)
                    if raw is None:
                        return
                    try:
                        payload = json.loads(raw.decode("utf-8"))
                        summary = parent.on_ppg_received(payload)
                    except Exception as exc:  # noqa: BLE001
                        self._send_json(400, {"ok": False, "error": str(exc)})
                        return
                    self._send_json(200, {"ok": True, **summary})
                    return

                self._send_json(404, {"ok": False, "error": "Not found"})

        httpd = ThreadingHTTPServer((self.host, self.requested_port), Handler)
        self.port = int(httpd.server_address[1])
        self._httpd = httpd
        self._thread = threading.Thread(target=httpd.serve_forever, daemon=True)
        self._thread.start()
        return self.port

    def set_adb_serial(self, serial: str | None) -> None:
        self._adb_serial = serial

    def stop(self) -> None:
        if self._adb_serial and shutil.which("adb"):
            subprocess.run(
                ["adb", "-s", self._adb_serial, "reverse", "--remove", f"tcp:{self.port}"],
                text=True,
                capture_output=True,
                check=False,
            )
            self._adb_serial = None
        if self._httpd is not None:
            try:
                self._httpd.shutdown()
                self._httpd.server_close()
            except Exception:  # noqa: BLE001
                pass
            self._httpd = None
        self._thread = None
