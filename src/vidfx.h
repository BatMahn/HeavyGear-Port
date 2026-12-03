#ifndef HG_VIDFX_H
#define HG_VIDFX_H

#include <stdint.h>

enum { VIDFX_ORIGINAL, VIDFX_SMOOTH, VIDFX_SCANLINES, VIDFX_CRT, VIDFX_CRT_CURVED, VIDFX_COUNT };
typedef struct vidfx vidfx;

vidfx *vidfx_new(void);
void vidfx_free(vidfx *v);
/* Prepare a packed RGB24 frame, at most 4096 pixels per side. Output is no smaller than the source
 * and at most 8192 pixels per side. Both functions return -1 on invalid input or allocation failure. */
int vidfx_prepare(vidfx *v, int mode, const uint8_t *rgb, int sw, int sh, int ow, int oh);
/* Render RGB24 rows y0 through y1-1. Out points at the start of the band. Bands can run in parallel. */
int vidfx_rows(const vidfx *v, uint8_t *out, int pitch, int y0, int y1);

#endif
