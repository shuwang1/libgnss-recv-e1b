#ifndef OSNMA_H
#define OSNMA_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>

/**
 * @brief Initialize the OSNMA validator state
 */
void e1b_osnma_init(void);

/**
 * @brief Feed a new 40-bit OSNMA word from an I/NAV page (words 1-5, 16-20)
 * 
 * @param osnma_bits The 40 bits of the OSNMA section extracted from the page (aligned to LSB)
 * @param prn Satellite PRN
 * @param gst_week Galileo System Time week of the page
 * @param gst_tow Galileo System Time time of week of the page
 */
void e1b_osnma_process_page(const uint8_t *osnma_bits, int prn, uint32_t gst_week, uint32_t gst_tow);

/**
 * @brief Check if a satellite's ephemeris is currently authenticated
 * 
 * @param prn Satellite PRN
 * @return true if successfully authenticated by OSNMA, false otherwise
 */
bool e1b_osnma_is_authenticated(int prn);

#ifdef __cplusplus
}
#endif

#endif /* OSNMA_H */
