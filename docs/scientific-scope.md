# HBME Scientific Scope (v0.1)

HBME (Human Biofrequency Mapping Engine) provides two strictly independent,
offline signal-processing pipelines:

1. **Fingerprint Spatial Analysis (FSA)** — extracts spatial ridge frequency in
   `cycles/pixel` (and `cycles/mm` **only** when explicit scanner PPI is
   provided), ridge tangent orientation in `[0, 180)` degrees, peak contrast in
   `dB`, algorithmic patch confidence in `[0, 1]`, and valid-area fraction.
2. **Physical Vibration Analysis (PVA)** — computes Welch Power Spectral Density
   (`(m/s^2)^2/Hz`), dominant temporal frequency (`Hz`), RMS acceleration
   (`m/s^2`), peak absolute acceleration (`m/s^2`), and crest factor for
   calibrated, uniformly sampled mechanical acceleration recordings.

## Explicit Non-Claims and Out-of-Scope Items

- Spatial frequency (`cycles/mm`) and temporal frequency (`Hz`) are distinct
  physical quantities. HBME does not convert between them and emits no combined
  "human frequency" score.
- HBME does not infer EEG/brainwave states, health status, organ resonance, or
  therapeutic effects.
- HBME performs no biometric identity matching, enrollment, or search.
- Sensor mounting affects measured frequency response (see ISO 5348:2021);
  software cannot undo analogue aliasing present in sampled inputs.
