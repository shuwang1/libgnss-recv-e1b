#ifndef OUTPUT_H
#define OUTPUT_H

#ifdef __cplusplus
extern "C" {
#endif

#include "pvt_solver.h"
#include <stdio.h>

/**
 * @brief Output an NMEA GPGGA string to the specified file stream
 * 
 * @param sol Output PVT solution
 * @param tow Time of Week (s)
 * @param out Output file stream (e.g., stdout or a file)
 */
void e1b_output_nmea(const pvt_solution_t *sol, double tow, FILE *out);

/**
 * @brief Output RINEX 3.0x observation header
 * 
 * @param out Output file stream
 */
void e1b_output_rinex_header(FILE *out);

#ifdef __cplusplus
}
#endif

#endif /* OUTPUT_H */
