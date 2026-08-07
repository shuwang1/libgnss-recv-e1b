#ifndef PSEUDORANGE_H
#define PSEUDORANGE_H

#ifdef __cplusplus
extern "C" {
#endif

#include "channel.h"
#include "pvt_solver.h"

/**
 * @brief Computes observables (pseudorange, doppler, carrier phase) from channel measurements.
 * 
 * @param chans       Array of tracking channels
 * @param num_chans   Number of channels
 * @param current_tow Current time of week (s)
 * @param obs         Output array of PVT observables (must be allocated to at least num_chans)
 * @return Number of valid observables generated
 */
int e1b_compute_pseudoranges(const e1b_channel_t *chans, int num_chans, double current_tow, pvt_obs_t *obs);

#ifdef __cplusplus
}
#endif

#endif /* PSEUDORANGE_H */
