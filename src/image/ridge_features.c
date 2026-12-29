#include "image/image_internal.h"

#include <math.h>
#include <stdlib.h>

static int is_unique_half_plane_bin(size_t n, size_t kx, int ky_signed)
{
    size_t half = n / 2u;
    int is_even = ((n % 2u) == 0u);

    if (kx > 0u && kx < half) {
        return 1;
    }
    if (kx == 0u && ky_signed > 0) {
        return 1;
    }
    if (is_even && kx == half && ky_signed > 0) {
        return 1;
    }
    if (!is_even && kx == half) {
        return 1;
    }
    return 0;
}

static double spectrum_power_at_signed(
    const hbme_complex_t *spectrum,
    size_t n,
    size_t cols,
    int kx_in,
    int ky_in)
{
    int n_int = (int)n;
    int kx = kx_in;
    int ky = ky_in;
    size_t idx;
    double re;
    double im;

    while (ky < 0) {
        ky += n_int;
    }
    ky %= n_int;

    /* Map negative or > n/2 kx via Hermitian conjugate symmetry F[-k] = conj(F[k]). */
    if (kx < 0) {
        kx = -kx;
        ky = (n_int - ky) % n_int;
    } else if ((size_t)kx >= cols) {
        kx = n_int - kx;
        ky = (n_int - ky) % n_int;
    }

    idx = (size_t)ky * cols + (size_t)kx;
    re = spectrum[idx].re;
    im = spectrum[idx].im;
    return re * re + im * im;
}

static double parabolic_offset(double l_minus, double l_center, double l_plus)
{
    double denom = l_minus - 2.0 * l_center + l_plus;
    double delta;

    if (fabs(denom) < 1e-12) {
        return 0.0;
    }
    delta = 0.5 * (l_minus - l_plus) / denom;
    if (!isfinite(delta)) {
        return 0.0;
    }
    if (delta < -0.5) {
        delta = -0.5;
    } else if (delta > 0.5) {
        delta = 0.5;
    }
    return delta;
}

static double clamp_01(double v)
{
    if (v < 0.0) {
        return 0.0;
    }
    if (v > 1.0) {
        return 1.0;
    }
    return v;
}

void hbme_fp_analyze_patch_spectrum(
    const hbme_complex_t *spectrum,
    size_t n,
    double min_cycles_per_px,
    double max_cycles_per_px,
    double ppi_x,
    double ppi_y,
    int physical_scale_available,
    uint8_t reject_low_contrast,
    hbme_fp_patch_feature_t *out_feature)
{
    size_t cols = n / 2u + 1u;
    size_t half = n / 2u;
    size_t ky;
    size_t kx;
    int found = 0;
    size_t best_kx = 0u;
    size_t best_ky = 0u;
    int best_ky_signed = 0;
    double best_power = -1.0;
    double total_band_power = 0.0;
    size_t band_bin_count = 0u;
    double peak_3x3_power = 0.0;
    size_t peak_3x3_count = 0u;
    double bg_mean;
    double contrast_db;
    double rho;
    double confidence;
    double dx;
    double dy;
    double fx_ref;
    double fy_ref;
    double f_px;
    double f_mm = 0.0;
    double angle_deg;
    int dkx;
    int dky;

    out_feature->flags = 0u;
    out_feature->ridge_frequency_cycles_per_px = 0.0;
    out_feature->ridge_frequency_cycles_per_mm = 0.0;
    out_feature->ridge_orientation_deg = 0.0;
    out_feature->peak_contrast_db = 0.0;
    out_feature->confidence = 0.0;

    for (ky = 0u; ky < n; ++ky) {
        int ky_signed = (ky <= half) ? (int)ky : (int)ky - (int)n;
        double fy = (double)ky_signed / (double)n;
        for (kx = 0u; kx < cols; ++kx) {
            double fx;
            double f_rad;
            hbme_complex_t v;
            double p;

            if (!is_unique_half_plane_bin(n, kx, ky_signed)) {
                continue;
            }
            fx = (double)kx / (double)n;
            f_rad = hypot(fx, fy);
            if (f_rad < min_cycles_per_px || f_rad > max_cycles_per_px) {
                continue;
            }

            v = spectrum[ky * cols + kx];
            p = v.re * v.re + v.im * v.im;
            total_band_power += p;
            band_bin_count += 1u;

            if (!found || p > best_power) {
                found = 1;
                best_power = p;
                best_kx = kx;
                best_ky = ky;
                best_ky_signed = ky_signed;
            }
        }
    }

    if (!found || best_power <= 1e-30 || band_bin_count == 0u) {
        out_feature->flags = reject_low_contrast ? HBME_FP_FEATURE_LOW_CONFIDENCE : 0u;
        return;
    }

    /* Sum power in 3x3 neighborhood around peak (within unique half-plane). */
    for (dky = -1; dky <= 1; ++dky) {
        for (dkx = -1; dkx <= 1; ++dkx) {
            int nkx = (int)best_kx + dkx;
            int nky_s = best_ky_signed + dky;
            int n_half = (int)half;
            if (nky_s > n_half) {
                nky_s -= (int)n;
            } else if (nky_s < -n_half) {
                nky_s += (int)n;
            }
            if (nkx >= 0 && (size_t)nkx < cols &&
                is_unique_half_plane_bin(n, (size_t)nkx, nky_s)) {
                double fx = (double)nkx / (double)n;
                double fy = (double)nky_s / (double)n;
                double f_rad = hypot(fx, fy);
                if (f_rad >= min_cycles_per_px && f_rad <= max_cycles_per_px) {
                    peak_3x3_power += spectrum_power_at_signed(spectrum, n, cols, nkx, nky_s);
                    peak_3x3_count += 1u;
                }
            }
        }
    }

    if (band_bin_count > peak_3x3_count) {
        bg_mean = (total_band_power - peak_3x3_power) / (double)(band_bin_count - peak_3x3_count);
    } else {
        bg_mean = total_band_power / (double)band_bin_count;
    }
    if (bg_mean < 1e-30) {
        bg_mean = 1e-30;
    }

    contrast_db = 10.0 * log10(best_power / bg_mean);
    if (contrast_db < 0.0 || !isfinite(contrast_db)) {
        contrast_db = 0.0;
    }
    rho = (total_band_power > 0.0) ? (peak_3x3_power / total_band_power) : 0.0;
    confidence = clamp_01(0.5 * rho + 0.5 * clamp_01(contrast_db / 20.0));

    /* Sub-bin parabolic interpolation on log-power using Hermitian symmetry. */
    {
        double lc = log(spectrum_power_at_signed(spectrum, n, cols, (int)best_kx, (int)best_ky) + 1e-30);
        double lx_m = log(spectrum_power_at_signed(spectrum, n, cols, (int)best_kx - 1, (int)best_ky) + 1e-30);
        double lx_p = log(spectrum_power_at_signed(spectrum, n, cols, (int)best_kx + 1, (int)best_ky) + 1e-30);
        double ly_m = log(spectrum_power_at_signed(spectrum, n, cols, (int)best_kx, (int)best_ky - 1) + 1e-30);
        double ly_p = log(spectrum_power_at_signed(spectrum, n, cols, (int)best_kx, (int)best_ky + 1) + 1e-30);
        dx = parabolic_offset(lx_m, lc, lx_p);
        dy = parabolic_offset(ly_m, lc, ly_p);
    }

    fx_ref = ((double)best_kx + dx) / (double)n;
    fy_ref = ((double)best_ky_signed + dy) / (double)n;
    f_px = hypot(fx_ref, fy_ref);

    if (physical_scale_available) {
        double fx_mm = fx_ref * ppi_x / HBME_MM_PER_INCH;
        double fy_mm = fy_ref * ppi_y / HBME_MM_PER_INCH;
        f_mm = hypot(fx_mm, fy_mm);
    }

    /*
     * Ridge tangent orientation in image coordinates (+x right, +y down),
     * clockwise from +x in [0, 180) degrees:
     *   0 deg   = horizontal ridges
     *   90 deg  = vertical ridges
     * Wave vector (fx, fy) is perpendicular to the ridge tangent.
     */
    angle_deg = atan2(fx_ref, -fy_ref) * (180.0 / HBME_PI);
    while (angle_deg < 0.0) {
        angle_deg += 180.0;
    }
    while (angle_deg >= 180.0) {
        angle_deg -= 180.0;
    }
    if (angle_deg == 0.0) {
        angle_deg = 0.0; /* Normalize -0.0 */
    }

    out_feature->ridge_frequency_cycles_per_px = f_px;
    out_feature->ridge_frequency_cycles_per_mm = f_mm;
    out_feature->ridge_orientation_deg = angle_deg;
    out_feature->peak_contrast_db = contrast_db;
    out_feature->confidence = confidence;

    if (reject_low_contrast &&
        (contrast_db < HBME_FP_MIN_PEAK_CONTRAST_DB || confidence < HBME_FP_MIN_CONFIDENCE)) {
        out_feature->flags = HBME_FP_FEATURE_LOW_CONFIDENCE;
    } else {
        uint32_t flags = HBME_FP_FEATURE_VALID;
        if (physical_scale_available) {
            flags |= HBME_FP_FEATURE_HAS_CYCLES_PER_MM;
        }
        out_feature->flags = flags;
    }
}
