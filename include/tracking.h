/*
 * tracking.h — Galileo E1-B tracking loops (FLL/PLL/DLL + CN0 + false-lock).
 *
 * Extracted from channel.c.  The two entry points are called from the
 * channel state machine; everything else is static inside tracking.c.
 */
#ifndef E1B_TRACKING_H
#define E1B_TRACKING_H

#include "channel.h"

/* Reset tracking sub-state for a fresh lock (preserves code_rate_trim). */
void e1b_tracking_init( E1B_Tracking_t *trk );

/* Run one code period of tracking: correlate → FLL/PLL → DLL → CN0 →
 * I/NAV feed → false-lock monitor → measurement snapshot. */
void e1b_tracking_process(
        E1B_Channel_t *ch,
        const Complex_f_t *window );

/* Coast carrier and code NCOs across dropped sample blocks in realtime mode */
void e1b_tracking_coast( E1B_Channel_t *ch, uint64_t dropped_samples );

/* True when at least one correlator tap (prompt, or E/L for sampled BOC(1,1))
 * retains power above the deep-fade floor relative to mean_prompt_pwr. */
bool e1b_tracking_fade_tap_holds_power(bool cboc, double prompt_pwr,
                                       double e_pwr, double l_pwr,
                                       double mean_prompt_pwr);

#endif /* E1B_TRACKING_H */
