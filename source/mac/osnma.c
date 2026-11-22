#include "osnma.h"
#include "galileo_osnma.h"
#include <stdio.h>
#include <string.h>

/* Thread-safe per-PRN Galileo OSNMA subframe reassembler & verifier state (RM-06). */
static galileo_osnma_sv_t s_osnma_svs[37];
static bool s_osnma_inited = false;

void e1b_osnma_init(void)
{
#ifdef _OPENMP
    #pragma omp critical(e1b_osnma)
#endif
    {
        for (int p = 0; p <= 36; p++) {
            galileo_osnma_sv_init(&s_osnma_svs[p], p);
        }
        s_osnma_inited = true;
    }
}

void e1b_osnma_process_page(const uint8_t *osnma_bits, int prn, uint32_t gst_week, uint32_t gst_tow)
{
    (void)gst_week;
    if (!osnma_bits || prn < 1 || prn > 36) return;

#ifdef _OPENMP
    #pragma omp critical(e1b_osnma)
#endif
    {
        if (!s_osnma_inited) {
            for (int p = 0; p <= 36; p++) {
                galileo_osnma_sv_init(&s_osnma_svs[p], p);
            }
            s_osnma_inited = true;
        }
        galileo_osnma_feed_page(&s_osnma_svs[prn], osnma_bits, gst_tow);
    }
}

bool e1b_osnma_is_authenticated(int prn)
{
    if (prn < 1 || prn > 36) return false;
    bool auth = false;
#ifdef _OPENMP
    #pragma omp critical(e1b_osnma)
#endif
    {
        auth = s_osnma_inited ? s_osnma_svs[prn].authenticated : false;
    }
    return auth;
}
