#include "pcx.h"

#include "bytes.h"

#include <stdlib.h>
#include <string.h>

int pcx_parse(const uint8_t *d, size_t len, hg_pcx *p)
{
    memset(p, 0, sizeof *p);
    if (len < 128 || d[0] != 0x0a || d[2] != 1 || d[3] != 8 || (d[65] != 1 && d[65] != 3)) return -1;
    int planes = d[65];
    int x0 = rd_u16(d + 4), y0 = rd_u16(d + 6), x1 = rd_u16(d + 8), y1 = rd_u16(d + 10), bpl = rd_u16(d + 66);
    int w = x1 - x0 + 1, h = y1 - y0 + 1;
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || bpl < w) return -1;
    size_t stride = (size_t)bpl * planes;
    uint8_t *row = malloc(stride);
    if (!row) return -1;
    if (planes == 3) p->rgb = malloc((size_t)w * h * sizeof *p->rgb);
    else p->px = malloc((size_t)w * h);
    if (!p->rgb && !p->px) goto bad;
    p->w = w; p->h = h; p->bpl = bpl;
    if (planes == 1 && len >= 128 + 769 && d[len - 769] == 0x0c) {
        len -= 769;
        memcpy(p->pal, d + len + 1, sizeof p->pal);
        p->has_pal = 1;
    }
    size_t o = 128;
    for (int y = 0; y < h; y++) {
        size_t pos = 0;
        while (pos < stride) {
            if (o >= len) goto bad;
            uint8_t c = d[o++];
            size_t n = 1;
            if ((c & 0xc0) == 0xc0) {
                n = c & 0x3f;
                if (!n || o >= len) goto bad;
                c = d[o++];
            }
            if (n > stride - pos) goto bad;
            memset(row + pos, c, n);
            pos += n;
        }
        if (p->px) {
            memcpy(p->px + (size_t)y * w, row, (size_t)w);
        } else {
            uint8_t (*dst)[3] = p->rgb + (size_t)y * w;
            for (int x = 0; x < w; x++) {
                dst[x][0] = row[x];
                dst[x][1] = row[bpl + x];
                dst[x][2] = row[2 * bpl + x];
            }
        }
    }
    free(row);
    return 0;
bad:
    free(row);
    pcx_free(p);
    return -1;
}

void pcx_free(hg_pcx *p)
{
    free(p->px);
    free(p->rgb);
    memset(p, 0, sizeof *p);
}
