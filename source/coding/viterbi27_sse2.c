#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mac/viterbi27.h"

#if defined(__SSE2__) || defined(__x86_64__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)

#include <xmmintrin.h>
#include <emmintrin.h>

static inline int parity_sse2(int x) {
    x ^= (x >> 16);
    x ^= (x >> 8);
    x ^= (x >> 4);
    x ^= (x >> 2);
    x ^= (x >> 1);
    return x & 1;
}

typedef union { unsigned char c[64]; __m128i v[4]; } metric_t;
typedef union { unsigned long w[2]; unsigned char c[8]; unsigned short s[4]; } decision_t;
union branchtab27 { unsigned char c[32]; __m128i v[2];} Branchtab27_sse2[2];
static int Init_sse2 = 0;

/* State info for instance of Viterbi decoder */
struct v27_sse2 {
  metric_t metrics1; /* path metric buffer 1 */
  metric_t metrics2; /* path metric buffer 2 */
  decision_t *dp;          /* Pointer to current decision */
  metric_t *old_metrics,*new_metrics; /* Pointers to path metrics, swapped on every bit */
  decision_t *decisions;   /* Beginning of decisions for block */
};

/* Initialize Viterbi decoder for start of new frame */
int init_viterbi27_sse2(void *p, int starting_state) {
  struct v27_sse2 *vp = (struct v27_sse2 *)p;
  int i;

  for(i = 0; i < 64; i++)
    vp->metrics1.c[i] = 63;

  vp->old_metrics = &vp->metrics1;
  vp->new_metrics = &vp->metrics2;
  vp->dp = vp->decisions;
  vp->old_metrics->c[starting_state & 63] = 0; /* Bias known start state */
  return 0;
}

/* Create a new instance of a Viterbi decoder */
void *create_viterbi27_sse2(int len) {
  struct v27_sse2 *vp;
  int state;

  if(!Init_sse2){
    /* Initialize branch tables */
    for(state = 0; state < 32; state++){
      Branchtab27_sse2[0].c[state] = parity_sse2((2 * state) & V27POLYA) ? 255 : 0;
      Branchtab27_sse2[1].c[state] = parity_sse2((2 * state) & V27POLYB) ? 255 : 0;
    }
    Init_sse2++;
  }
  
  // Use aligned malloc for SSE2
#if defined(_WIN32)
  vp = (struct v27_sse2 *)_aligned_malloc(sizeof(struct v27_sse2), 16);
#else
  if (posix_memalign((void **)&vp, 16, sizeof(struct v27_sse2)) != 0) return NULL;
#endif
  
  if (vp) {
#if defined(_WIN32)
    vp->decisions = (decision_t *)_aligned_malloc((len + 6) * sizeof(decision_t), 16);
#else
    if (posix_memalign((void **)&vp->decisions, 16, (len + 6) * sizeof(decision_t)) != 0) {
        free(vp);
        return NULL;
    }
#endif
    init_viterbi27_sse2(vp, 0);
  }

  return vp;
}

/* Viterbi chainback */
int chainback_viterbi27_sse2(
      void *p,
      unsigned char *data, /* Decoded output data */
      unsigned int nbits, /* Number of data bits */
      unsigned int endstate) /* Terminal encoder state */ {
  struct v27_sse2 *vp = (struct v27_sse2 *)p;
  decision_t *d = vp->decisions;

  endstate %= 64;
  endstate <<= 2;

  d += 6; /* Look past tail */
  while(nbits-- != 0){
    int k;

    k = (d[nbits].c[(endstate >> 2) / 8] >> ((endstate >> 2) % 8)) & 1;
    data[nbits >> 3] = endstate = (endstate >> 1) | (k << 7);
  }
  return 0;
}

/* Delete instance of a Viterbi decoder */
void delete_viterbi27_sse2(void *p) {
  struct v27_sse2 *vp = (struct v27_sse2 *)p;

  if(vp != NULL){
#if defined(_WIN32)
    _aligned_free(vp->decisions);
    _aligned_free(vp);
#else
    free(vp->decisions);
    free(vp);
#endif
  }
}

int update_viterbi27_blk_sse2(void *p, unsigned char *syms, int nbits) {
  struct v27_sse2 *vp = (struct v27_sse2 *)p;
  decision_t *d = (decision_t *)vp->dp;

  while(nbits--){
    __m128i sym0v,sym1v;
    void *tmp;
    int i;
    
    sym0v = _mm_set1_epi8(syms[0]);
    sym1v = _mm_set1_epi8(syms[1]);
    syms += 2;

    for(i=0;i<2;i++){
      __m128i decision0,decision1,metric,m_metric,m0,m1,m2,m3,survivor0,survivor1;

      /* Form branch metrics */
      metric = _mm_avg_epu8(_mm_xor_si128(Branchtab27_sse2[0].v[i],sym0v),_mm_xor_si128(Branchtab27_sse2[1].v[i],sym1v));
      metric = _mm_srli_epi16(metric,3);
      metric = _mm_and_si128(metric,_mm_set1_epi8(31));
      m_metric = _mm_sub_epi8(_mm_set1_epi8(31),metric);
    
      /* Add branch metrics to path metrics */
      m0 = _mm_adds_epu8(vp->old_metrics->v[i],metric);
      m3 = _mm_adds_epu8(vp->old_metrics->v[2+i],metric);
      m1 = _mm_adds_epu8(vp->old_metrics->v[2+i],m_metric);
      m2 = _mm_adds_epu8(vp->old_metrics->v[i],m_metric);
    
      /* Compare and select, using modulo arithmetic */
      decision0 = _mm_cmpgt_epi8(_mm_sub_epi8(m0,m1),_mm_setzero_si128());
      decision1 = _mm_cmpgt_epi8(_mm_sub_epi8(m2,m3),_mm_setzero_si128());
      survivor0 = _mm_or_si128(_mm_and_si128(decision0,m1),_mm_andnot_si128(decision0,m0));
      survivor1 = _mm_or_si128(_mm_and_si128(decision1,m3),_mm_andnot_si128(decision1,m2));
 
      /* Pack each set of decisions into 16 bits */
      d->s[2*i] = _mm_movemask_epi8(_mm_unpacklo_epi8(decision0,decision1));
      d->s[2*i+1] = _mm_movemask_epi8(_mm_unpackhi_epi8(decision0,decision1));

      /* Store surviving metrics */
      vp->new_metrics->v[2*i] = _mm_unpacklo_epi8(survivor0,survivor1);
      vp->new_metrics->v[2*i+1] = _mm_unpackhi_epi8(survivor0,survivor1);
    }
    
    // Normalization to prevent overflow
    if (vp->new_metrics->c[0] > 105) {
        __m128i min_val = vp->new_metrics->v[0];
        min_val = _mm_min_epu8(min_val, vp->new_metrics->v[1]);
        min_val = _mm_min_epu8(min_val, vp->new_metrics->v[2]);
        min_val = _mm_min_epu8(min_val, vp->new_metrics->v[3]);

        // Horizontal min for bytes in min_val
        __m128i min2 = _mm_srli_si128(min_val, 8);
        min_val = _mm_min_epu8(min_val, min2);
        min2 = _mm_srli_si128(min_val, 4);
        min_val = _mm_min_epu8(min_val, min2);
        min2 = _mm_srli_si128(min_val, 2);
        min_val = _mm_min_epu8(min_val, min2);
        min2 = _mm_srli_si128(min_val, 1);
        min_val = _mm_min_epu8(min_val, min2);
        
        // Broadcast the lowest byte
        min_val = _mm_unpacklo_epi8(min_val, min_val);
        min_val = _mm_unpacklo_epi16(min_val, min_val);
        min_val = _mm_shuffle_epi32(min_val, 0);

        vp->new_metrics->v[0] = _mm_subs_epu8(vp->new_metrics->v[0], min_val);
        vp->new_metrics->v[1] = _mm_subs_epu8(vp->new_metrics->v[1], min_val);
        vp->new_metrics->v[2] = _mm_subs_epu8(vp->new_metrics->v[2], min_val);
        vp->new_metrics->v[3] = _mm_subs_epu8(vp->new_metrics->v[3], min_val);
    }

    d++;
    /* Swap pointers to old and new metrics */
    tmp = vp->old_metrics;
    vp->old_metrics = vp->new_metrics;
    vp->new_metrics = tmp;
  }
  vp->dp = d;
  return 0;
}

#endif
