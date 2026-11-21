/*
 * acquisition.c — Galileo E1-B FFT-based acquisition using libgnss-util.
 *
 * Doppler × code-phase search using FFT correlation with the BOC(1,1)
 * replica. Non-coherent accumulation over T_ACQ seconds, peak detection,
 * CN0 estimation, and a lock decision returned to the channel state
 * machine (which performs the transitions).
 *
 * Delegates core FFT execution and peak search to libgnss-util:
 *   - acquisition_config.h / acquisition_proc()
 *   - peak_search.h / search_peak()
 */
#include "acquisition.h"
#include "tracking.h"
#include "constants.h"
#include "logger.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>

/* === tuning constants === */
#define T_ACQ                0.01
/* CN0_THRESHOLD_LOCKED and PSPR_MIN_THRESHOLD live in acquisition.h so a gate
 * can report the bar it measured against.
 *
 * PSPR_MIN_THRESHOLD was 1.2 and is 2.0.  Measured on the Tokyo capture with
 * both visible satellites on air (tests/validation/test_acq_residual_ghost.c
 * records the full set): every dead replica carries a residual hump whose
 * second-peak ratio lands at 1.02-1.24 -- PRN 05 1.076, PRN 25 1.182, PRN 09
 * 1.238 at its best and 1.215 in the dwell that actually admitted it -- while
 * the satellites that are transmitted measure 20.4-21.1.  A bar at 1.2 sat
 * three percent under the largest non-signal in the set, so admission depended
 * on which replica happened to be luckiest, not on whether a satellite was
 * behind it.  2.0 keeps 1.6x of margin below the worst non-signal and 1.7x
 * above the weakest signal the receiver admits at all (3.55 at a commanded
 * 45 dB-Hz; at 40 dB-Hz the pnr bar already refuses admission, so the change
 * costs no sensitivity that was working). */

/* Cross-dwell confirmation: a dwell that clears both thresholds above is
 * admitted only if the previous completed dwell of this channel peaked in the
 * same part of the Doppler axis.
 *
 * Why it is needed: `cn0` below is not a C/N0 measurement but
 * 10*log10(pnr-1) - 10*log10(T) with pnr = peak / mean-of-surface, so at the
 * 4 ms primary period the 35 dB-Hz gate asks for pnr >= 13.6, while the
 * max/mean of a 480 x 9936-cell pure-noise surface is itself ~13.5
 * (ln(N_eff) + 0.577 over ~4e5 effectively independent cells). The gate sits
 * on the noise distribution, which is measured, not inferred: a stream with no
 * satellite in it admitted 1 channel in 36 over 400 dwells, at pnr 14.5
 * (tests/validation/test_acq_false_lock.c). A noise maximum has no reason to
 * recur in the same bin row, so a second dwell removes it.
 *
 * Code phase is deliberately NOT compared: it walks with code Doppler at
 * code_sp * d / fc ~= 21 samples per period at the edge of the 12 kHz window,
 * so a code-phase agreement test would reject real satellites rather than
 * noise. */
#define CONFIRM_DOPPLER_BINS 2      /* 50.1 Hz steps: +/-100 Hz */
#define CONFIRM_MAX_PENDING  8      /* re-dwells allowed before calling it a miss */

/* Opt-in diagnostic (blind-zone investigation): per-dwell decision trace,
 * enabled with E1B_ACQ_DUMP and bounded to 80 lines so it cannot flood.  Its
 * only job is to separate "the surface holds no peak" from "a peak was found
 * and a gate threw it away" -- those point at different code and cannot be told
 * apart from outside the correlator.  Inert unless the variable is set. */
static int acq_dump_budget = -1;
static int acq_dump_take(void)
{
    int take = 0;
#ifdef _OPENMP
    #pragma omp critical(e1b_acq_diag)
#endif
    {
        if (acq_dump_budget < 0)
            acq_dump_budget = getenv("E1B_ACQ_DUMP") ? 80 : 0;
        if (acq_dump_budget > 0) {
            acq_dump_budget--;
            take = 1;
        }
    }
    return take;
}

/* E1B_ACQ_PROFILE=<path>: write the winning row of the surface once, one
 * "<cell> <power>" line per code cell.  The decision trace reports the peak's
 * magnitude but not its shape, and the two candidate explanations for the
 * blind band need separating: a peak that is sharp but small says the replica
 * loses correlation at that offset, while a peak spread over many cells says
 * the code is not in the same place every period.  Once per process, so a
 * sweep of one phase is what gets profiled. */
static void acq_profile_row(const float *spectrum, int code_sp, int nfreqbin,
                            int bin)
{
    static const char *path;
    static const char *which;
    static int probed, done;
#ifdef _OPENMP
    #pragma omp critical(e1b_acq_diag)
#endif
    {
        if (!probed) {
            path = getenv("E1B_ACQ_PROFILE");
            which = getenv("E1B_ACQ_PROFILE_BIN");   /* "win" (default) or a bin */
            probed = 1;
        }
        if (path && !done && spectrum) {
            int use_bin = bin;
            if (which && strcmp(which, "win") != 0) {
                int want = atoi(which);
                if (want < 0 || want >= nfreqbin) {
                    fprintf(stderr, "[ACQPROFILE] bin %d outside [0,%d)\n", want, nfreqbin);
                    use_bin = -1;
                } else {
                    use_bin = want;
                }
            }
            if (use_bin >= 0) {
                FILE *f = fopen(path, "w");
                if (f) {
                    const float *row = &spectrum[(size_t)use_bin * (size_t)code_sp];
                    for (int i = 0; i < code_sp; i++)
                        fprintf(f, "%d %.9g\n", i, (double)row[i]);
                    fclose(f);
                    done = 1;
                }
            }
        }
    }
}

/* Contiguous width of the winning cell's mainlobe: how many adjacent cells in
 * the same Doppler row stay above half the peak power.
 *
 * Kept because it is a measured NEGATIVE result, and the alternative is to
 * re-derive the same wrong hypothesis next time.  Peak width looks like the
 * obvious discriminator between a satellite and a residual hump -- the ghost's
 * row has 73 cells above half its peak against 1 for a real one -- but those
 * cells are scattered elsewhere in the row, not around the winner.  Walked
 * contiguously from the peak, the hump is 1 cell wide too (neighbours at 8% of
 * peak), and a sweep of 35 (capture, PRN) pairs reports width 1 for every
 * satellite and every non-satellite.  Width separates nothing; the second-peak
 * ratio does (see CONFIRM_DOPPLER_BINS above and PSPR_MIN_THRESHOLD below).
 *
 * Circular in the code axis: the epoch can sit at either end of the row. */
static int acq_mainlobe_width(const float *row, int code_sp, int peak_idx,
                              float half)
{
    if (!row || code_sp <= 0) return 0;
    int w = 1;
    for (int i = 1; i < code_sp; i++) {
        int l = (peak_idx - i + code_sp) % code_sp;
        int r = (peak_idx + i) % code_sp;
        if (row[l] <= half && row[r] <= half) break;
        if (row[l] > half) w++;
        if (row[r] > half) w++;
    }
    return w;
}

/* === grid management === */

void e1b_acq_reset_grid( E1B_Acquisition_t *acq )
{
    if ( acq && acq->cpt )
    {
        acquisition_compute_reset_power( acq->cpt, acq->cfg.nfreqbin );
    }
}

/* === state transitions === */

static void acquisition_start(E1B_Channel_t *ch)
{
    e1b_acq_reset_grid( &ch->acq );

    ch->acq.num_periods = 0;
    ch->acq.pending_streak = 0;
    ch->num_idl_periods = 0;
    ch->trk.num_periods = 0;
    ch->state = E1B_ST_ACQ;
}

void e1b_channel_admit_acquisition(E1B_Channel_t *ch)
{
    ch->wants_acq = false;
    acquisition_start(ch);
}

/* === acquisition search === */

bool e1b_acquisition_process (
        E1B_Acquisition_t *acq,
        const Complex_f_t *window,
        double code_sec,
        int code_len,
        e1b_acq_result_t *out )
{
    if ( !acq || !acq->cpt || !window || !out ) { return false; }
    out->locked = false;
    out->pending_confirm = false;

    const int nfreqbin = acq->cfg.nfreqbin;
    const int code_sp  = acq->cpt->codelen_sample;

    /* Execute 1D Parallel Code Phase Search across all Doppler bins.
     *
     * Hand over the whole two-period window, not just the current period.
     * libgnss-util's contract (acquisition_config.h, "Coherent gain") is
     * explicit: with num_samples >= 2 * codelen_sample every one of the
     * codelen_sample lags sums a full period, whereas a single period "still
     * gives the right index, but the sum tapers as the lag grows because only
     * the overlapping samples remain".  Power goes as the square of that
     * overlap, so passing one period made acquisition blind across most of the
     * code phase: measured, peak power fell to 0.25 of its lag-0 value at half
     * a period of offset and to the noise floor at 100 samples of lag, with the
     * taper predicted to three significant figures over the whole ladder.
     * The caller already maintains the previous period in the first half of
     * this buffer, so the second period costs nothing. */
    if (acquisition_proc( &acq->cfg, window, (size_t)(2 * code_sp) ) != 0)
    {
        return false;
    }

    acq->num_periods += 1;
    if ( acq->num_periods * code_sec < T_ACQ ) return false;

    /* Dwell time T_ACQ reached: evaluate 2D correlation surface */
    Acquisition_Peak_t peak;
    int exclusion_window = (int) llround( (double) code_sp / (double) code_len * 2.0 );
    if (exclusion_window < 4)
    {
        exclusion_window = 4;
    }

    if (search_peak( &peak, &acq->cfg, acq->cpt->powerspectrum,
                     code_sp, nfreqbin, exclusion_window) != 0)
    {
        if ( acq->num_fails < 0xffffffffu) acq->num_fails++;
        acq->have_last_peak = false;   /* nothing to confirm against next time */
        out->locked = false;
        if (acq_dump_take())
            fprintf(stderr, "[ACQDUMP] NO PEAK FOUND in surface\n");
        return true;
    }

    /* Sub-bin Doppler (Hz) relative to the fi-centered grid (see
     * calc_doppler_in_Hz); tracking mixes at fi + doppler_hz to match. */
    double doppler_hz = (double) calc_doppler_in_Hz(peak.estimated_doppler_bin,
                                                    acq->cfg.fmaxdoppler,
                                                    nfreqbin);

    /* libgnss-util 28719ad restated the correlation convention: the row
     * index IS the lag - "a replica delayed by d peaks at index d, not at
     * (N - d)... Consumers that place a correlator at a window offset should
     * pass this index straight through". The old circular-grid habit of
     * handing tracking code_sp - peak starts the loop on the mirrored code
     * phase (two periods apart whenever the epoch is mid-window), which the
     * DLL cannot recover from at BOC sidelobe spacing. Sub-chip
     * interpolation is kept. */
    double code_offset = fmod((double) peak.code_phase_interp, (double) code_sp);
    if (code_offset < 0.0) code_offset += code_sp;

    double cn0 = (double) calc_cn0_in_dB( peak.pnr, (float) code_sec );
    acq->cn0  = cn0;
    acq->pspr = (double) peak.pspr;
    acq->pnr  = (double) peak.pnr;

    /* A dwell may qualify on its own merits; only two consecutive dwells
     * agreeing on the Doppler bin admit the channel (see CONFIRM_DOPPLER_BINS).
     * pspr is INFINITY when no second peak is resolvable (ideal, noise-free
     * synthetics), so the plain >= gate needs no bypass. */
    bool qualified = (cn0 >= CN0_THRESHOLD_LOCKED) &&
                     ((double) peak.pspr >= PSPR_MIN_THRESHOLD);
    bool confirmed = acq->have_last_peak &&
                     (abs(peak.doppler_bin - acq->last_peak_bin) <= CONFIRM_DOPPLER_BINS);
    acq->last_peak_bin = peak.doppler_bin;
    acq->have_last_peak = true;

    out->locked          = qualified && confirmed;
    out->doppler_hz      = doppler_hz;
    out->code_off_sec    = code_offset / (double) code_sp * code_sec;
    out->code_offset_idx = (int) llround(code_offset) % code_sp;
    out->cn0             = cn0;
    out->pspr            = (double) peak.pspr;
    out->pnr             = (double) peak.pnr;

    if (acq_dump_take())
    {
        const float *win_row = &acq->cpt->powerspectrum[(size_t)peak.doppler_bin * (size_t)code_sp];
        int width = acq_mainlobe_width(win_row, code_sp, peak.code_phase_sample,
                                       peak.peak_power * 0.5f);
        fprintf(stderr,
                "[ACQDUMP] bin=%4d cell=%5d peak=%.4g floor=%.4g 2nd=%.4g "
                "pnr=%8.2f pspr=%7.3f width=%4d cn0=%5.1f qual=%d conf=%d lock=%d\n",
                peak.doppler_bin, peak.code_phase_sample,
                (double)peak.peak_power, (double)peak.noise_floor,
                (double)peak.second_peak_power, (double)peak.pnr,
                (double)peak.pspr, width, cn0, qualified, confirmed, out->locked);
    }

    acq_profile_row(acq->cpt->powerspectrum, code_sp, nfreqbin, peak.doppler_bin);

    /* Qualified but still one opinion short: this is not a failed search, so it
     * must not inherit the idle backoff (measured: charging it as a failure
     * pushed synthtest's time-to-lock from 12 ms to 3.03 s and tripped its 2 s
     * assertion). Bounded so a surface that keeps qualifying in a *shifting*
     * bin cannot hold the channel in a permanent re-dwell. */
    out->pending_confirm = qualified && !confirmed &&
                           (acq->pending_streak < CONFIRM_MAX_PENDING);

    if (out->locked)
    {
        acq->pending_streak = 0;
        acq->have_last_peak = false;   /* the next search re-earns confirmation */
    }
    else if (out->pending_confirm)
    {
        acq->pending_streak++;
    }
    else if (acq->num_fails < 0xffffffffu)
    {
        acq->num_fails++;
    }
    return true;
}
