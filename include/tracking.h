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
void e1b_tracking_init(e1b_channel_t *ch);

/* Run one code period of tracking: correlate → FLL/PLL → DLL → CN0 →
 * I/NAV feed → false-lock monitor → measurement snapshot. */
void e1b_tracking_process(e1b_channel_t *ch, const e1b_cf_t *window);

#endif /* E1B_TRACKING_H */
