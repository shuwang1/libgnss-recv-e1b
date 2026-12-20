#ifndef E1B_SIGMF_META_H
#define E1B_SIGMF_META_H

#include "channel.h"

/* Resolve the receiver modulation from a companion SigMF metadata file.
 * Constellation signal tokens take precedence; generator global metadata is
 * the fallback for captures whose signals list only carries the band name. */
e1b_modulation_t e1b_sigmf_detect_modulation(const char *meta_path);

#endif /* E1B_SIGMF_META_H */
