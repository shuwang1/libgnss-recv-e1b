/* readtest — verify sequential period-by-period reads == one big read. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recording.h"
#include "signal.h"

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr,"usage: %s <file> <fs>\n",argv[0]); return 2; }
    double fs = atof(argv[2]);
    int n = (int)(fs * E1B_E1_CODE_PERIOD);
    int P = 20; /* compare first 20 periods */

    e1b_recording_t r1, r2;
    e1b_recording_open(&r1, argv[1], E1B_IQ_2XF32, fs);
    e1b_recording_open(&r2, argv[1], E1B_IQ_2XF32, fs);

    e1b_cf_t *big = malloc((size_t)P * n * sizeof(e1b_cf_t));
    e1b_recording_read(&r1, 0, (size_t)P * n, big);   /* one big read */

    e1b_cf_t *per = malloc((size_t)n * sizeof(e1b_cf_t));
    long mism = 0;
    for (int p = 0; p < P; p++) {
        e1b_recording_read(&r2, (long)p * n, (size_t)n, per);  /* period-by-period */
        for (int i = 0; i < n; i++) {
            if (big[(long)p*n+i].re != per[i].re || big[(long)p*n+i].im != per[i].im) {
                if (mism < 3) printf("  mismatch period %d sample %d: big=(%.4f,%.4f) per=(%.4f,%.4f)\n",
                    p,i, big[(long)p*n+i].re, big[(long)p*n+i].im, per[i].re, per[i].im);
                mism++;
            }
        }
    }
    printf("readtest: %ld mismatches over %d periods (%s)\n", mism, P, mism? "FAIL":"OK");
    return mism ? 1 : 0;
}
