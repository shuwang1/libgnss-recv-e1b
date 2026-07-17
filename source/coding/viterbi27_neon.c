#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mac/viterbi27.h"

#if defined(__ARM_NEON) || defined(__aarch64__)

#include <arm_neon.h>

static inline int parity_neon(int x) {
    x ^= (x >> 16);
    x ^= (x >> 8);
    x ^= (x >> 4);
    x ^= (x >> 2);
    x ^= (x >> 1);
    return x & 1;
}

typedef union { unsigned char c[64]; uint8x16_t v[4]; } metric_t;
typedef union { unsigned long w[2]; unsigned char c[8]; unsigned short s[4]; } decision_t;
union branchtab27 { unsigned char c[32]; uint8x16_t v[2];} Branchtab27_neon[2];
static int Init_neon = 0;

/* State info for instance of Viterbi decoder */
struct v27_neon {
  metric_t metrics1; /* path metric buffer 1 */
  metric_t metrics2; /* path metric buffer 2 */
  decision_t *dp;          /* Pointer to current decision */
  metric_t *old_metrics,*new_metrics; /* Pointers to path metrics, swapped on every bit */
  decision_t *decisions;   /* Beginning of decisions for block */
};

/* Initialize Viterbi decoder for start of new frame */
int init_viterbi27_neon(void *p, int starting_state) {
  struct v27_neon *vp = (struct v27_neon *)p;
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
void *create_viterbi27_neon(int len) {
  struct v27_neon *vp;
  int state;

  if(!Init_neon){
    /* Initialize branch tables */
    for(state = 0; state < 32; state++){
      Branchtab27_neon[0].c[state] = parity_neon((2 * state) & V27POLYA) ? 255 : 0;
      Branchtab27_neon[1].c[state] = parity_neon((2 * state) & V27POLYB) ? 255 : 0;
    }
    Init_neon++;
  }
  
  if (posix_memalign((void **)&vp, 16, sizeof(struct v27_neon)) != 0) return NULL;
  
  if (vp) {
    if (posix_memalign((void **)&vp->decisions, 16, (len + 6) * sizeof(decision_t)) != 0) {
        free(vp);
        return NULL;
    }
    init_viterbi27_neon(vp, 0);
  }

  return vp;
}

/* Viterbi chainback */
int chainback_viterbi27_neon(
      void *p,
      unsigned char *data, /* Decoded output data */
      unsigned int nbits, /* Number of data bits */
      unsigned int endstate) /* Terminal encoder state */ {
  struct v27_neon *vp = (struct v27_neon *)p;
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
void delete_viterbi27_neon(void *p) {
  struct v27_neon *vp = (struct v27_neon *)p;

  if(vp != NULL){
    free(vp->decisions);
    free(vp);
  }
}

static inline uint16_t movemask_neon(uint8x16_t input) {
    const uint8x16_t bit_mask = { 1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128 };
    uint8x16_t minput = vandq_u8(input, bit_mask);
    uint8x8_t tmp = vpadd_u8(vget_low_u8(minput), vget_high_u8(minput));
    tmp = vpadd_u8(tmp, tmp);
    tmp = vpadd_u8(tmp, tmp);
    return vget_lane_u16(vreinterpret_u16_u8(tmp), 0);
}

int update_viterbi27_blk_neon(void *p, unsigned char *syms, int nbits) {
  struct v27_neon *vp = (struct v27_neon *)p;
  decision_t *d = (decision_t *)vp->dp;

  while(nbits--){
    uint8x16_t sym0v,sym1v;
    void *tmp;
    int i;
    
    sym0v = vdupq_n_u8(syms[0]);
    sym1v = vdupq_n_u8(syms[1]);
    syms += 2;

    for(i=0;i<2;i++){
      uint8x16_t decision0,decision1,metric,m_metric,m0,m1,m2,m3,survivor0,survivor1;

      /* Form branch metrics */
      metric = vrhaddq_u8(veorq_u8(Branchtab27_neon[0].v[i],sym0v),veorq_u8(Branchtab27_neon[1].v[i],sym1v));
      metric = vreinterpretq_u8_u16(vshrq_n_u16(vreinterpretq_u16_u8(metric),3));
      metric = vandq_u8(metric,vdupq_n_u8(31));
      m_metric = vsubq_u8(vdupq_n_u8(31),metric);
    
      /* Add branch metrics to path metrics */
      m0 = vqaddq_u8(vp->old_metrics->v[i],metric);
      m3 = vqaddq_u8(vp->old_metrics->v[2+i],metric);
      m1 = vqaddq_u8(vp->old_metrics->v[2+i],m_metric);
      m2 = vqaddq_u8(vp->old_metrics->v[i],m_metric);
    
      /* Compare and select, using modulo arithmetic */
      decision0 = vcgtq_s8(vreinterpretq_s8_u8(vsubq_u8(m0,m1)),vdupq_n_s8(0));
      decision1 = vcgtq_s8(vreinterpretq_s8_u8(vsubq_u8(m2,m3)),vdupq_n_s8(0));
      survivor0 = vorrq_u8(vandq_u8(decision0,m1),vbicq_u8(m0,decision0));
      survivor1 = vorrq_u8(vandq_u8(decision1,m3),vbicq_u8(m2,decision1));
 
      /* Pack each set of decisions into 16 bits */
      d->s[2*i] = movemask_neon(vzip1q_u8(decision0,decision1));
      d->s[2*i+1] = movemask_neon(vzip2q_u8(decision0,decision1));

      /* Store surviving metrics */
      vp->new_metrics->v[2*i] = vzip1q_u8(survivor0,survivor1);
      vp->new_metrics->v[2*i+1] = vzip2q_u8(survivor0,survivor1);
    }
    
    // Normalization to prevent overflow
    if (vp->new_metrics->c[0] > 105) {
        uint8x16_t min_val = vp->new_metrics->v[0];
        min_val = vminq_u8(min_val, vp->new_metrics->v[1]);
        min_val = vminq_u8(min_val, vp->new_metrics->v[2]);
        min_val = vminq_u8(min_val, vp->new_metrics->v[3]);

        // Horizontal min for bytes in min_val
        uint8x8_t min_half = vmin_u8(vget_low_u8(min_val), vget_high_u8(min_val));
        min_half = vpmin_u8(min_half, min_half);
        min_half = vpmin_u8(min_half, min_half);
        min_half = vpmin_u8(min_half, min_half);
        min_val = vdupq_lane_u8(min_half, 0);

        vp->new_metrics->v[0] = vqsubq_u8(vp->new_metrics->v[0], min_val);
        vp->new_metrics->v[1] = vqsubq_u8(vp->new_metrics->v[1], min_val);
        vp->new_metrics->v[2] = vqsubq_u8(vp->new_metrics->v[2], min_val);
        vp->new_metrics->v[3] = vqsubq_u8(vp->new_metrics->v[3], min_val);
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
