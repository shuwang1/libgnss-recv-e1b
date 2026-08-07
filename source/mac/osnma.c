#include "osnma.h"
#include <stdio.h>
#include <string.h>

/* Global state for OSNMA. In a full implementation, this holds TESLA chain 
 * states, MAC buffers, and ECDSA context. */
static bool s_authenticated_prns[37];

void e1b_osnma_init(void)
{
    memset(s_authenticated_prns, 0, sizeof(s_authenticated_prns));
    /* TODO: Initialize crypto library (e.g., mbedTLS) and load root public keys (PKID). */
}

void e1b_osnma_process_page(const uint8_t *osnma_bits, int prn, uint32_t gst_week, uint32_t gst_tow)
{
    (void)osnma_bits;
    (void)gst_week;
    (void)gst_tow;

    if (prn < 1 || prn > 36) return;
    
    /* 
     * Full OSNMA Processing Steps:
     * 1. Reassemble DSM-KROOT blocks across pages.
     * 2. Verify ECDSA signature of KROOT using PKID (Public Key).
     * 3. Derive MAC keys via SHA-256 (TESLA chain).
     * 4. Accumulate I/NAV navigation data words.
     * 5. Verify MACs attached in the OSNMA sections.
     * 6. Mark PRN as authenticated if MAC is valid.
     */
     
    /* For now, just a placeholder. When integrated with crypto, set to true on success. */
    s_authenticated_prns[prn] = false;
}

bool e1b_osnma_is_authenticated(int prn)
{
    if (prn < 1 || prn > 36) return false;
    return s_authenticated_prns[prn];
}
