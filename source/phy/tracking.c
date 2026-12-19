/*
 * tracking.c — Galileo E1-B tracking loops.
 *
 * FLL/PLL carrier tracking, DLL code tracking with PI rate-trim integrator,
 * CN0 estimation, and the Galileo half-symbol-rate Costas false-lock monitor.
 * Extracted from channel.c; operates on ch->trk.* sub-state.
 */
#include "tracking.h"
#include "constants.h"
#include "logger.h"
#include "correlators.h"
#include "tracking_loop_discrimination.h"
#include "tracking_loop_nco.h"

#include <string.h>
#include <math.h>

/* === tuning constants (from channel.rs) === */
#define SP_CORR        0.5
#define NEUTRAL_CORR   40.0
#define T_FPULLIN      1.0
#define T_NPULLIN      1.5
#define HALF_RATE_WINDOW 6.0
#define HALF_RATE_EARLY_WINDOW 1.0
#define T_DLL          0.01
#define T_CN0          1.0
#define CN0_MEAN_ALPHA 0.2
#define B_FLL_WIDE     10.0
#define B_FLL_NARROW   2.0
#define B_PLL_WIDE     10.0
#define B_PLL_NARROW   5.0
#define T_PLL_SETTLE   1.5   /* wide-PLL settling window (s) after FLL hand-off */
#define B_DLL          0.5
#define CN0_THRESHOLD_LOST   22.0
#define DEEP_FADE_POWER_RATIO 0.10
#define DEEP_FADE_LOST_PERIODS 12
#define CBOC_LOW_RATE_MAX_FS   5000000.0  /* 4.092 MS/s grid chatter band */
#define CBOC_LOW_CN0_MAX_DBHZ  46.0

static inline double cd_norm(Complex_t c) { return cabs(c); }
static inline double cd_norm_sqr(Complex_t c) { return creal(c) * creal(c) + cimag(c) * cimag(c); }

/* Library discriminators take float complex; correlator taps are double
 * complex. The downcast is immaterial after a full-period integration. */
static inline Complex_float_t cf_of_cd(Complex_t c)
{
    return (float)creal(c) + (float)cimag(c) * I;
}

static double trk_elapsed( const E1B_Tracking_t *trk, double code_sec )
{
    return trk->num_periods * code_sec;
}


/* === prompt ring === */
static void prompt_push( E1B_Tracking_t *trk, Complex_t v )
{
    if ( trk->prompt_count == E1B_PROMPT_RING )
    {
        memmove ( &trk->prompt[0],  &trk->prompt[1],
                (E1B_PROMPT_RING - 1) * sizeof(Complex_t));
        trk->prompt_count--;
    }
    trk->prompt[ trk->prompt_count++ ] = v;
}


static Complex_t prompt_back( const E1B_Tracking_t *trk )
{
    return trk->prompt[ trk->prompt_count - 1 ];
}

static Complex_t prompt_from_back( const E1B_Tracking_t *trk, int k )
{
    return trk->prompt[ trk->prompt_count - 1 - k ];
}

/* === public entry points === */

void e1b_tracking_init( E1B_Tracking_t *trk )
{
    trk->doppler_hz = 0.0;
    trk->cn0 = 0.0;
    trk->accum_doppler_cyc = 0.0;
    trk->code_off_sec = 0.0;
    /* code_rate_trim deliberately survives re-locks (front-end skew constant). */
    trk->disc_saturated_streak = 0;
    trk->err_phase = 0.0;
    trk->mean_prompt_pwr = 0.0;
    trk->weak_prompt_streak = 0;
    trk->err_code_prev_kh = 0.0;
    trk->sum_corr_p = trk->sum_corr_e = trk->sum_corr_l = trk->sum_corr_noise = 0.0;
    trk->tx_phase_ref_ts = 0.0;
    trk->tx_phase_ref = 0.0;
    trk->last_code_off_samples = 0.0;
    trk->num_periods = 0;
    trk->num_tx_codes = 0.0;
    trk->prompt_count = 0;
    trk->half_rate_checked = false;
    /* PELN tap geometry in chips: prompt, early, late, and the noise tap
     * that feeds the C/N0 denominator. */
    trk->corr.spacing_chip[0] = 0.0f;
    trk->corr.spacing_chip[1] = (float)SP_CORR;
    trk->corr.spacing_chip[2] = (float)-SP_CORR;
    trk->corr.spacing_chip[3] = (float)NEUTRAL_CORR;
    trk->corr.carr_phase_cycle = 0.0;
    trk->corr.code_phase_chip = 0.0;
    
    /* Initialize loop filter type (default: CURRENT = K&H PLL + custom DLL) */
    trk->loop_filter = E1B_LOOP_FILTER_DEFAULT;
    
    /* Initialize Tustin loop filter state if selected (will be set from channel config) */
    if (trk->loop_filter == E1B_LOOP_FILTER_TUSTIN) {
        /* Tustin init will be done when channel config is available */
    }
}

static int advance_code_and_carrier_phase(
        E1B_Tracking_t *trk,
        double code_sec,
        bool invert_spectrum,
        float fi,
        double fc,
        float fs )
{
    int wrap_dir = 0;
    double tau    = code_sec;
    double fc_cur = fi + trk->doppler_hz;
    trk->accum_doppler_cyc += trk->doppler_hz * tau;
    double aid = invert_spectrum ? -1.0 : 1.0;
    trk->code_off_sec -= aid * trk->doppler_hz / fc * tau;

    if ( trk->code_off_sec >= code_sec )
    {
        /* Window slid +1 period while offset stepped back -1 period:
         * re-correlating the same transmitted code period M. */
        trk->code_off_sec -= code_sec;
        if (trk->prompt_count > 0)
        {
            trk->num_tx_codes -= 1.0;
            trk->prompt_count--;
            trk->num_periods--;
            wrap_dir = -1;
        }
    } else if (trk->code_off_sec < 0.0)
    {
        /* Window slid +1 period while offset stepped forward +1 period:
         * skipping transmitted code period M+1 and correlating M+2. */
        trk->code_off_sec += code_sec;
        if (trk->prompt_count > 0)
        {
            trk->num_tx_codes += 1.0;
            prompt_push( trk, prompt_back(trk) );
            trk->num_periods++;
            wrap_dir = +1;
        }
    }

    double code_off = trk->code_off_sec * fs;
    trk->phi = fi * tau + trk->accum_doppler_cyc + fc_cur * trk->code_off_sec;
    trk->last_code_off_samples = code_off;
    return wrap_dir;
}

/* The BOC/CBOC correlator replica advances at the nominal code rate across the
 * integration window, so its fit is centred on the integration midpoint, not
 * on the epoch. Extrapolate that code phase to the epoch with the
 * carrier-derived code-rate offset, wrapping code phase and integer epoch
 * together. The 4.092 MS/s low-C/N0 CBOC corruption band needs the opposite
 * sign from the other regimes to cancel the frozen correlator's grid-cell
 * quantization bias. */
static void measurement_clock_from_tracker(
        const E1B_Tracking_t *trk,
        double code_sec,
        double fc,
        bool invert_spectrum,
        bool low_rate_chatter,
        double *trk_phase,
        double *code_off_sec )
{
    double aid = invert_spectrum ? -1.0 : 1.0;
    double eps = aid * trk->doppler_hz / fc;
    if (!low_rate_chatter)
        eps = -eps;
    double x = trk->code_off_sec
             + (0.5 * code_sec - trk->code_off_sec) * eps;
    double phase = *trk_phase;
    if (x < 0.0) {
        x += code_sec;
        phase += code_sec;
    } else if (x >= code_sec) {
        x -= code_sec;
        phase -= code_sec;
    }
    *trk_phase = phase;
    *code_off_sec = x;
}

static void tracking_compute_correlation (
        E1B_Tracking_t *trk,
        const uint32_t *prn_code_bits_61,
        bool cboc,
        const Complex_f_t *window,
        float fs,
        float fi,
        int code_sp,
        int code_len,
        Complex_t *p,
        Complex_t *e,
        Complex_t *l,
        Complex_t *nz )
{
    int n = code_sp;
    int code_idx = (int) trk->last_code_off_samples;
    int lo = code_idx >= 0 ? code_idx : n + code_idx;
    if (lo < 0) lo = 0;
    if (lo + n > 2 * n) lo = 2 * n - n;

    Correlator_t *c = & trk->corr;
    double code_len_scaled = c->code_len_chip;
    double scale = code_len_scaled / (double)code_len;

    /* Keep the Early/Late taps half a subchip apart. A narrower pair resolves
     * the receiver's sample-grid plateaus instead of the true code phase at
     * low samples-per-subchip rates, biasing the DLL by nearly a quarter
     * subchip (~37 m). */
    trk->corr.spacing_chip[1] = (float)(SP_CORR * scale);
    trk->corr.spacing_chip[2] = (float)(-SP_CORR * scale);
    trk->corr.spacing_chip[3] = (float)(NEUTRAL_CORR * scale);

    /* Fused carrier wipe + P/E/L/noise correlation in one pass. The
     * closed-form carrier phase from advance_code_and_carrier_phase()
     * (cycles) feeds the correlator's DDS directly; the fractional part of
     * the code offset — which the old integer-sample shift truncated —
     * initializes the replica code phase from the nominal subchip width.
     * The replica keeps the nominal rate so it sweeps past the frozen
     * correlator's quantized cell plateaus, and its epoch measurement is
     * extrapolated by measurement_clock_from_tracker(). */
    double chips_per_sample = code_len_scaled / (double) code_sp;
    c->carr_cycle_per_sample = ( fi + trk->doppler_hz ) / fs;
    c->carr_phase_cycle = trk->phi;
    c->code_chip_per_sample = chips_per_sample;
    c->code_phase_chip = -( trk->last_code_off_samples - code_idx ) * chips_per_sample;

    if (cboc && prn_code_bits_61) {
        /* Composite CBOC data replica = alpha*BOC(1,1) + beta*BOC(6,1).
         * Both binary replicas run from the same starting phases; the second
         * correlator's advanced state is discarded so the NCO advances once. */
        Correlator_t c61 = *c;
        c61.code = prn_code_bits_61;
        correlate_peln_auto(c, window + lo, (size_t)n);
        correlate_peln_auto(&c61, window + lo, (size_t)n);
        const double alpha = sqrt(10.0 / 11.0);
        const double beta = sqrt(1.0 / 11.0);
        for (int j = 0; j < NUM_CORRELATES; j++)
            c->correlated[j] = alpha * c->correlated[j] + beta * c61.correlated[j];
    } else {
        correlate_peln_auto(c, window + lo, (size_t)n);
    }

    *p  = c->correlated[0];
    *e  = c->correlated[1];
    *l  = c->correlated[2];
    *nz = c->correlated[3];
}

static void run_fll( E1B_Tracking_t *trk, double code_sec )
{
    if ( trk->num_periods < 2 ) return;
    Complex_t c1 = prompt_from_back( trk, 0 );
    Complex_t c2 = prompt_from_back( trk, 1 );

    Complex_float_t prompt_f[2];
    prompt_f[0] = cf_of_cd(c1);
    prompt_f[1] = cf_of_cd(c2);

    /* BPSK-insensitive 2-quadrant FLL discriminator (radians) */
    float err_rad = fll_estimate_freq_error(prompt_f);
    /* radians -> cycles per update; applied to the Doppler NCO in Hz via
     * the 1st-order proportional gain 4*BW (wide bandwidth during pull-in). */
    double err_freq = (double)err_rad / (2.0 * M_PI);

    double b = trk_elapsed( trk, code_sec ) < T_FPULLIN / 2.0 ? B_FLL_WIDE : B_FLL_NARROW;
    trk->doppler_hz += b / 0.25 * err_freq;
}

static void run_pll( E1B_Tracking_t *trk, Complex_t p, double code_sec )
{
    Complex_float_t pf = cf_of_cd(p);
    if (crealf(pf) == 0.0f && cimagf(pf) == 0.0f) return;

    /* Two-quadrant BPSK-insensitive Costas discriminator in radians [-pi/2, +pi/2] */
    float err_phase_rad = pll_costas_2q_estimate_phase_error(pf);

    /* Adaptive PLL bandwidth: wide during pull-in/settling (first T_PLL_SETTLE
     * seconds of tracking), narrow once phase-locked.  Halving B_PLL from 10
     * to 5 Hz reduces the phase-error variance by 3 dB, which is the margin
     * needed for I/NAV decode at low sample rates (2.046 MS/s) where the
     * correlator's phase resolution is coarser.  The wide window covers the
     * FLL hand-off transient (FLL runs for T_FPULLIN=1 s, PLL takes over with
     * residual frequency error that needs a wider loop to absorb). */
    double b_pll = trk_elapsed(trk, code_sec) < T_PLL_SETTLE ? B_PLL_WIDE : B_PLL_NARROW;

    if (trk->loop_filter == E1B_LOOP_FILTER_TUSTIN) {
        // Tustin bilinear z-transform PLL
        double pll_nco = loop2_filter_update(&trk->pll_tustin, (double)err_phase_rad, code_sec);
        trk->doppler_hz += pll_nco / (2.0 * M_PI);
    } else if (trk->loop_filter == E1B_LOOP_FILTER_KH) {
        // Standard K&H PLL (pll_nco_wrapped with Costas wrap)
        PLL_Config_t pll_cfg = {
            .T = code_sec,
            .pll_bw = (float)b_pll
        };
        float phase_err[2] = { (float)trk->err_phase, err_phase_rad };
        float nco_rad_s = pll_nco_wrapped(&pll_cfg, phase_err, M_PI_F / 2.0f);
        trk->doppler_hz += (double)nco_rad_s / (2.0 * M_PI);
        trk->err_phase = (double)err_phase_rad;
    } else {
        // DEFAULT: Current implementation (K&H PLL with Costas wrap)
        PLL_Config_t pll_cfg = {
            .T = code_sec,
            .pll_bw = (float)b_pll
        };
        float phase_err[2] = { (float)trk->err_phase, err_phase_rad };
        float nco_rad_s = pll_nco_wrapped(&pll_cfg, phase_err, M_PI_F / 2.0f);
        trk->doppler_hz += (double)nco_rad_s / (2.0 * M_PI);
        trk->err_phase = (double)err_phase_rad;
    }
}

static void run_dll (
        E1B_Tracking_t *trk,
        double code_sec,
        int code_len,
        float tau_dll,
        Complex_t p,
        Complex_t e,
        Complex_t l,
        bool cboc_low_rate_chatter )
{
    int n = (int)(T_DLL / code_sec);
    if (n < 1) n = 1;

    /* Coherent dot-product discriminator: (E - L) * conj(P) cancels the
     * +/-1 E1-B data bit in every 4 ms period while eliminating non-coherent
     * squaring loss and MAI side-lobe bias. */
    Complex_float_t e_cf = cf_of_cd(e), p_cf = cf_of_cd(p), l_cf = cf_of_cd(l);
    Complex_float_t el = e_cf - l_cf;
    double dot_el = (double)crealf(el * conjf(p_cf));
    double p_pow  = (double)crealf(p_cf * conjf(p_cf));

    trk->sum_corr_e += dot_el;
    trk->sum_corr_l += p_pow;
    if (trk->num_periods % n != 0) return;

    double sum_el  = trk->sum_corr_e;
    double sum_pow = trk->sum_corr_l;
    double disc = sum_el / (sum_pow + 1e-12);
    double err_code = disc / 2.0 * code_sec / code_len;
    double t_u = code_sec * n;

    trk->disc_saturated_streak = (fabs(disc) > 0.5) ? trk->disc_saturated_streak + 1 : 0;
    
    if (trk->loop_filter == E1B_LOOP_FILTER_TUSTIN) {
        // Tustin bilinear z-transform DLL
        double code_nco = loop2_filter_update(&trk->dll_tustin, err_code, t_u);
        trk->code_off_sec -= code_nco * t_u;
    } else if (trk->loop_filter == E1B_LOOP_FILTER_KH) {
        // Standard K&H DLL (dll_2nd_order_nco)
        DLL_Config_t dll_cfg = {
            .T = (float)t_u,
            .bw = (float)B_DLL
        };
        /* F05: persist the previous code error across DLL updates — feeding a
         * constant 0 as the previous sample collapses the 2nd-order K&H filter
         * to a proportional-only update and breaks its derivative action. */
        float code_err_arr[2] = { (float)trk->err_code_prev_kh, (float)err_code };
        float code_adj = dll_2nd_order_nco(&dll_cfg, code_err_arr);
        trk->err_code_prev_kh = err_code;
        trk->code_off_sec -= (double)code_adj * t_u;
    } else {
        // DEFAULT: Current implementation (custom PI rate-trim DLL)
        /* Narrower base code loop because the nominal-rate replica is more
         * sensitive to the frozen correlator's quantized grid cells. At
         * 4.092 MS/s CBOC and low C/N0, where three BOC(6,1) half-cycles fall
         * inside a sample, an even narrower loop keeps discriminator chatter
         * from biasing the code phase; carrier phase supplies the dynamics. */
        const double gain_scale = cboc_low_rate_chatter ? 0.03 : 0.25;
        bool pull_in = trk->disc_saturated_streak >= 3;
        double gain = (pull_in ? 0.5 * tau_dll / t_u : B_DLL / 0.25) * gain_scale;
        double elapsed = trk_elapsed( trk, code_sec );

        double dclamp = disc < -0.3 ? -0.3 : (disc > 0.3 ? 0.3 : disc);
        double err_learn = dclamp / 2.0 * code_sec / code_len;
        if (elapsed > T_FPULLIN)
        {
            trk->code_rate_trim -= 0.25 * B_DLL / tau_dll * gain_scale * err_learn * t_u;
        }
        trk->code_off_sec += trk->code_rate_trim * t_u;
        trk->code_off_sec -= gain * err_code * t_u;
    }
    
    trk->sum_corr_e = 0.0;
    trk->sum_corr_l = 0.0;
}

static void update_cn0 (
        E1B_Tracking_t *trk,
        double *mean_cn0,
        double code_sec,
        Complex_t p,
        Complex_t nz )
{
    trk->sum_corr_p += cd_norm_sqr(p);
    trk->sum_corr_noise += cd_norm_sqr(nz);
    int n = (int)(T_CN0 / code_sec);
    if (n < 1) n = 1;
    if (trk->num_periods % n != 0) return;
    if (trk->sum_corr_noise > 0.0)
    {
        double cn0 = 10.0 * log10(trk->sum_corr_p / trk->sum_corr_noise / code_sec);
        trk->cn0 += 0.5 * (cn0 - trk->cn0);

        if ( *mean_cn0 == 0.0) *mean_cn0 = trk->cn0;
        else *mean_cn0 += CN0_MEAN_ALPHA * (trk->cn0 - *mean_cn0);

    }
    trk->sum_corr_noise = 0.0;
    trk->sum_corr_p = 0.0;
}

/* Galileo half-symbol-rate Costas false-lock monitor (channel.rs). */
static bool monitor_code_carrier_consistency (
        E1B_Tracking_t *trk,
        double code_sec,
        double ts_sec,
        double fc,
        bool invert_spectrum,
        bool verbose,
        int prn )
{
    if (trk->half_rate_checked) return false;
    double tx_phase = trk_elapsed( trk, code_sec ) - trk->code_off_sec;
    if (trk->tx_phase_ref == 0.0) {
        if (trk_elapsed( trk, code_sec ) > T_FPULLIN + 4.0) {
            trk->tx_phase_ref_ts = ts_sec;
            trk->tx_phase_ref = tx_phase;
        }
        return false;
    }
    double dt = ts_sec - trk->tx_phase_ref_ts;
    if (dt < HALF_RATE_EARLY_WINDOW) return false;
    double code_dopp = ((tx_phase - trk->tx_phase_ref) / dt - 1.0) * fc;
    double phys_dopp = invert_spectrum ? -trk->doppler_hz : trk->doppler_hz;
    double div = code_dopp - phys_dopp;
    double stephz = 1.0 / (2.0 * code_sec);   /* 125 Hz for E1-B */
    /* The (85,165) bands centre on the +/- stephz half-symbol offsets, NOT
     * on zero, and that placement is now verified rather than assumed:
     * measured healthy div is 0.0 +/- 1.5 Hz across dopplers -1234.5..
     * +1234.5 Hz (after the code_sec double promotion killed the +75 Hz
     * float bias), and a forced one-step (+125 Hz) false lock reads
     * div=-122.3 and gets corrected back to truth (final err 0.0). */
    double k = 0.0;
    if (div > 85.0 && div < 165.0) k = 1.0;
    else if (div < -85.0 && div > -165.0) k = -1.0;
    if (k != 0.0) {
        trk->doppler_hz += k * stephz;
        trk->err_phase = 0.0;
        trk->code_rate_trim = 0.0;
        trk->sum_corr_p = 0.0;
        trk->sum_corr_noise = 0.0;
        if ( verbose )
        {
            LOG_W("E%02d: half-rate false lock corrected %+.0f Hz -> %.0f Hz ts=%.1f",
                  prn, k * stephz, trk->doppler_hz, ts_sec);
            
        }
        trk->half_rate_checked = true;
        return true;
    }
    if (dt < HALF_RATE_WINDOW) return false;
    trk->half_rate_checked = true;
    return false;
}

bool e1b_tracking_fade_tap_holds_power(bool cboc, double prompt_pwr,
                                       double e_pwr, double l_pwr,
                                       double mean_prompt_pwr)
{
    double tap_max_pwr = prompt_pwr;
    if (!cboc)
        tap_max_pwr = fmax(prompt_pwr, fmax(e_pwr, l_pwr));
    return tap_max_pwr >= DEEP_FADE_POWER_RATIO * mean_prompt_pwr;
}

void e1b_tracking_process(E1B_Channel_t *ch, const Complex_f_t *window)
{
    E1B_Tracking_t *trk = &ch->trk;
    double code_sec = ch->code_sec;

    int wrap_dir = advance_code_and_carrier_phase (
            trk,
            code_sec,
            ch->invert_spectrum,
            ch->fi,
            ch->fc,
            ch->fs );

    Complex_t p, e, l, nz;
    tracking_compute_correlation (
            trk,
            ch->trk.prn_code_bits_61,
            ch->modulation == E1B_MOD_CBOC,
            window,
            ch->fs,
            ch->fi,
            ch->code_sp,
            ch->code_len,
            &p,
            &e,
            &l,
            &nz );

    prompt_push( trk, p );
    trk->num_periods  += 1;
    trk->num_tx_codes += 1.0;
    ch->trk_periods   += 1;
    ch->trk_streak    += 1;
    if (ch->trk_streak > ch->max_trk_streak)
    {
        ch->max_trk_streak = ch->trk_streak;
    }

    if (trk->cn0 > ch->peak_cn0)
    {
        ch->peak_cn0 = trk->cn0;
    }

    ch->meas.trk_phase    = trk_elapsed( trk, code_sec );
    bool chatter = ch->modulation == E1B_MOD_CBOC &&
                   ch->fs <= CBOC_LOW_RATE_MAX_FS &&
                   trk->cn0 <= CBOC_LOW_CN0_MAX_DBHZ;
    measurement_clock_from_tracker( trk, code_sec, ch->fc, ch->invert_spectrum,
                                    chatter, &ch->meas.trk_phase,
                                    &ch->meas.code_off_sec );
    ch->meas.ts_sec       = ch->ts_sec;
    ch->meas.carrier_cyc  = trk->accum_doppler_cyc;
    ch->meas.lock_id      = ch->locks;
    ch->meas.carrier_hz   = ch->fc;
    ch->meas.doppler_hz   = trk->doppler_hz;

    /* Hold the PLL through deep prompt fades after settling so a noise
     * excursion cannot flip the BPSK half-cycle lock and reset the Hatch
     * smoother. Sampled BOC(1,1) also nulls the prompt for one or two periods
     * when a subcarrier edge crosses the sample grid; one of the one-sample
     * E/L taps still aligns, so recover the I/NAV symbol from it and only
     * treat a sustained fade as loss when neither tap retains power. Low-rate
     * CBOC keeps the old continuous prompt feed and suppresses fade-loss drops
     * so its smoother is not reset by grid-chatter nulls. */
    bool cboc = ch->modulation == E1B_MOD_CBOC;
    double prompt_pwr = cd_norm_sqr(p);
    double e_pwr = cd_norm_sqr(e), l_pwr = cd_norm_sqr(l);
    if (trk->mean_prompt_pwr <= 0.0) trk->mean_prompt_pwr = prompt_pwr;
    bool weak_prompt = trk_elapsed(trk, code_sec) >= T_PLL_SETTLE &&
                       prompt_pwr < 0.25 * trk->mean_prompt_pwr;
    bool deep_fade = weak_prompt &&
                     !e1b_tracking_fade_tap_holds_power(cboc, prompt_pwr, e_pwr,
                                                         l_pwr,
                                                         trk->mean_prompt_pwr);
    if (deep_fade)
        trk->weak_prompt_streak++;
    else
        trk->weak_prompt_streak = 0;
    if (!weak_prompt)
        trk->mean_prompt_pwr += 0.1 * (prompt_pwr - trk->mean_prompt_pwr);
    /* Low-rate CBOC tracks through grid chatter; its smoother must not be
     * reset by a transient fade drop. */
    bool fade_loss_enabled = !cboc || ch->fs > CBOC_LOW_RATE_MAX_FS;
    bool prompt_lost = fade_loss_enabled &&
                       trk->weak_prompt_streak >= DEEP_FADE_LOST_PERIODS;

    if ( trk_elapsed( trk, code_sec ) < T_FPULLIN )
    {
        run_fll( trk, code_sec);
    }else if (!weak_prompt)
    {
        run_pll( trk, p, code_sec);
    }else
    {
        trk->err_phase = 0.0;
    }

    run_dll( trk, code_sec, ch->code_len, ch->tau_dll, p, e, l,
             chatter );
    update_cn0( trk, &ch->mean_cn0, code_sec, p, nz );

    if (trk_elapsed( trk, code_sec ) >= T_NPULLIN) {
        if (cboc) {
            if (prompt_lost) {
                e1b_inav_invalidate_partial(&ch->nav);
                int skipped = wrap_dir > 0 ? 2 : (wrap_dir >= 0 ? 1 : 0);
                ch->nav.n_seen += (uint64_t)skipped;
            } else {
                if (wrap_dir > 0)
                    e1b_inav_feed(&ch->nav, 0.0, ch->ts_sec, ch->meas.trk_phase - code_sec);
                if (wrap_dir >= 0)
                    e1b_inav_feed(&ch->nav, creal(p), ch->ts_sec, ch->meas.trk_phase);
            }
        } else {
            double nav_re = creal(p);
            if (weak_prompt) {
                double tap_floor = 0.25 * trk->mean_prompt_pwr;
                if (e_pwr >= l_pwr && e_pwr > tap_floor)
                    nav_re = creal(e);
                else if (l_pwr > tap_floor)
                    nav_re = creal(l);
                else
                    nav_re = 0.0;
            }
            if (wrap_dir > 0)
                e1b_inav_feed(&ch->nav, nav_re, ch->ts_sec, ch->meas.trk_phase - code_sec);
            if (wrap_dir >= 0)
                e1b_inav_feed(&ch->nav, nav_re, ch->ts_sec, ch->meas.trk_phase);
        }
    }

    /* A half-rate correction changes the symbol clock, so a page part that
     * began under the false lock can no longer be completed coherently. */
    if (monitor_code_carrier_consistency(
            trk,
            code_sec,
            ch->ts_sec,
            ch->fc,
            ch->invert_spectrum,
            ch->verbose,
            ch->prn ))
        e1b_inav_invalidate_partial(&ch->nav);

    ch->meas.cn0 = trk->cn0;

    if (ch->verbose && trk->num_periods % 250 == 0) {
        double b_pll = trk_elapsed(trk, code_sec) < T_PLL_SETTLE ? B_PLL_WIDE : B_PLL_NARROW;
        double prompt_pwr = cd_norm_sqr(p);
        double noise_pwr = cd_norm_sqr(nz);
        LOG_I("E%02d: TRCK ts=%.2f cn0=%.1f dopp=%.1f code_off_us=%.3f trim_ns=%.2f pll_bw=%.0f words=%lu prompt_pwr=%.6e noise_pwr=%.6e",
              ch->prn, ch->ts_sec, trk->cn0, trk->doppler_hz,
              trk->code_off_sec * 1e6, trk->code_rate_trim * 1e9, b_pll, ch->nav.words_ok,
              prompt_pwr, noise_pwr);
    }

    if (prompt_lost || trk->cn0 < CN0_THRESHOLD_LOST)
        e1b_channel_idle_start(ch);
}

void e1b_tracking_coast(E1B_Channel_t *ch, uint64_t dropped_samples)
{
    if (!ch || ch->state != E1B_ST_TRACK) return;
    E1B_Tracking_t *trk = &ch->trk;
    double tau = (double)dropped_samples / ch->fs;
    double periods = tau / ch->code_sec;
    int int_periods = (int)round(periods);

    /* Carrier Doppler advance */
    double fc_cur = ch->fi + trk->doppler_hz;
    trk->accum_doppler_cyc += trk->doppler_hz * tau;

    /* Code phase advance with Doppler carrier-aiding + validated code_rate_trim */
    double aid = ch->invert_spectrum ? -1.0 : 1.0;
    trk->code_off_sec -= aid * trk->doppler_hz / ch->fc * tau;
    trk->code_off_sec += trk->code_rate_trim * tau;

    /* Wrap code phase to [0, code_sec) */
    double code_adv = floor(trk->code_off_sec / ch->code_sec);
    trk->code_off_sec -= code_adv * ch->code_sec;

    /* Advance code and period counters */
    trk->num_tx_codes += periods;
    trk->num_periods += int_periods;

    /* Recompute NCO carrier phase and sample code offset */
    trk->phi = ch->fi * tau + trk->accum_doppler_cyc + fc_cur * trk->code_off_sec;
    trk->last_code_off_samples = trk->code_off_sec * ch->fs;

    /* Update channel-level tracking statistics & transmit time */
    ch->trk_periods += (unsigned long)int_periods;
    ch->meas.trk_phase = trk_elapsed(trk, ch->code_sec);
    bool chatter = ch->modulation == E1B_MOD_CBOC &&
                   ch->fs <= CBOC_LOW_RATE_MAX_FS &&
                   trk->cn0 <= CBOC_LOW_CN0_MAX_DBHZ;
    measurement_clock_from_tracker(trk, ch->code_sec, ch->fc,
                                   ch->invert_spectrum, chatter,
                                   &ch->meas.trk_phase,
                                   &ch->meas.code_off_sec);
    ch->meas.carrier_cyc = trk->accum_doppler_cyc;

    /* Invalidate any in-progress I/NAV symbol/page-part buffers across the gap
     * so pre-gap and post-gap symbols can never be stitched together, while
     * advancing symbol index n_seen to preserve (-1)^n parity accounting. */
    if (dropped_samples > 0) {
        e1b_inav_invalidate_partial(&ch->nav);
    }
    ch->nav.symbols_fed += (unsigned long)int_periods;
    ch->nav.n_seen += (uint64_t)int_periods;
}
