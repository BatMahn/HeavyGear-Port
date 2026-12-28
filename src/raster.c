#include "raster.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

int raster_init(raster_target *t, int w, int h)
{
    *t = (raster_target){0};
    if (w <= 0 || h <= 0 || (size_t)w > SIZE_MAX / sizeof *t->color / (size_t)h ||
        (size_t)w > SIZE_MAX / sizeof *t->depth / (size_t)h) return -1;
    size_t count = (size_t)w * h;
    t->color = malloc(count * sizeof *t->color);
    t->depth = malloc(count * sizeof *t->depth);
    if (!t->color || !t->depth) {
        raster_free(t);
        return -1;
    }
    t->w = w;
    t->h = h;
    t->sample_scale = 1;
    return 0;
}

void raster_resolve_4x(const raster_target *t, uint32_t *color)
{
    for (int y = 0; y < t->h; y += 2) {
        const uint32_t *top = t->color + (size_t)y * t->w;
        const uint32_t *bottom = top + t->w;
        for (int x = 0; x < t->w; x += 2) {
            const uint32_t mask = 0x00ff00ffu;
            uint32_t rb = (top[x] & mask) + (top[x + 1] & mask) + (bottom[x] & mask) + (bottom[x + 1] & mask);
            uint32_t g = ((top[x] >> 8) & 255) + ((top[x + 1] >> 8) & 255)
                       + ((bottom[x] >> 8) & 255) + ((bottom[x + 1] >> 8) & 255);
            *color++ = 0xff000000u | (((rb + 0x00020002u) >> 2) & mask) | (((g + 2) >> 2) << 8);
        }
    }
}

void raster_free(raster_target *t)
{
    free(t->color);
    free(t->depth);
    memset(t, 0, sizeof *t);
}

void raster_clear(raster_target *t, uint32_t color)
{
    if (t->ops) { t->ops->clear(t, color, 0); return; }
    size_t n = (size_t)t->w * t->h;
    float depth = t->orthographic ? -INFINITY : 0.0f;
    for (size_t i = 0; i < n; i++) { t->color[i] = color; t->depth[i] = depth; }
}

void raster_clear_depth(raster_target *t)
{
    if (t->ops) { t->ops->clear(t, 0, 1); return; }
    memset(t->depth, 0, (size_t)t->w * t->h * sizeof *t->depth);
}

void raster_gpu_line(raster_target *t, const raster_vertex *a, const raster_vertex *b,
                     float width, uint32_t color, unsigned flags)
{
    float dx = b->x - a->x, dy = b->y - a->y;
    if (dx == 0.0f && dy == 0.0f) dx = 1.0f;
    float scale = width * 0.5f / hypotf(dx, dy);
    float x = -dy * scale, y = dx * scale;
    raster_vertex v[4] = {
        {.x = a->x - x, .y = a->y - y, .iw = a->iw, .r = 1, .g = 1, .b = 1, .fog = 1},
        {.x = b->x - x, .y = b->y - y, .iw = b->iw, .r = 1, .g = 1, .b = 1, .fog = 1},
        {.x = b->x + x, .y = b->y + y, .iw = b->iw, .r = 1, .g = 1, .b = 1, .fog = 1},
        {.x = a->x + x, .y = a->y + y, .iw = a->iw, .r = 1, .g = 1, .b = 1, .fog = 1}
    };
    t->ops->triangle(t, &v[0], &v[1], &v[2], NULL, color, flags);
    t->ops->triangle(t, &v[0], &v[2], &v[3], NULL, color, flags);
}

static uint32_t shade(uint32_t c, float lr, float lg, float lb, float f, uint32_t fog)
{
    if (lr > 1) lr = 1;
    if (lg > 1) lg = 1;
    if (lb > 1) lb = 1;
    if (f > 1) f = 1;
    if (f < 0) f = 0;
    float g = 1.0f - f;
    int r = (int)(((c >> 16) & 255) * lr * f + ((fog >> 16) & 255) * g);
    int gg = (int)(((c >> 8) & 255) * lg * f + ((fog >> 8) & 255) * g);
    int b = (int)((c & 255) * lb * f + (fog & 255) * g);
    return (c & 0xff000000u) | ((uint32_t)r << 16) | ((uint32_t)gg << 8) | (uint32_t)b;
}

static float edge(const raster_vertex *a, const raster_vertex *b, float x, float y)
{
    return (b->x - a->x) * (y - a->y) - (b->y - a->y) * (x - a->x);
}

void raster_shadow_triangle(raster_target *t, const raster_vertex *a, const raster_vertex *b, const raster_vertex *c,
                            const raster_depth_plane *plane, int opaque)
{
    if (t->ops) {
        t->ops->shadow(t, a, b, c, plane, opaque);
        return;
    }
    float area = edge(a, b, c->x, c->y);
    if (!isfinite(area) || fabsf(area) < 1e-6f) return;
    float minx = fminf(a->x, fminf(b->x, c->x)), maxx = fmaxf(a->x, fmaxf(b->x, c->x));
    float miny = fminf(a->y, fminf(b->y, c->y)), maxy = fmaxf(a->y, fmaxf(b->y, c->y));
    if (maxx < 0 || minx >= t->w || maxy < 0 || miny >= t->h) return;
    int x0 = (int)fmaxf(0, floorf(minx)), x1 = (int)fminf((float)t->w - 1, ceilf(maxx));
    int y0 = (int)fmaxf(0, floorf(miny)), y1 = (int)fminf((float)t->h - 1, ceilf(maxy));
    float sign = area < 0 ? -1.0f : 1.0f;
    for (int y = y0; y <= y1; y++) {
        float py = (float)y + 0.5f, row = plane->origin + plane->dy * py;
        for (int x = x0; x <= x1; x++) {
            float px = (float)x + 0.5f;
            if (edge(a, b, px, py) * sign < 0 || edge(b, c, px, py) * sign < 0 || edge(c, a, px, py) * sign < 0) continue;
            float iw = row + plane->dx * px;
            size_t i = (size_t)y * t->w + x;
            if (iw <= t->depth[i]) continue;
            t->depth[i] = iw;
            /* At alpha 128, rounding src * a + dst * (1 - a) with a black source halves each channel. */
            uint32_t rgb = opaque ? 0 : (t->color[i] & 0x00fefefeu) >> 1;
            t->color[i] = 0xff000000u | rgb;
        }
    }
}

static int wrap_texel(int pixel, int size, int mask)
{
    if (mask >= 0) return (int)((unsigned)pixel & (unsigned)mask);
    int wrapped = pixel % size;
    return wrapped < 0 ? wrapped + size : wrapped;
}

static void triangle(raster_target *t, const raster_vertex *restrict a, const raster_vertex *restrict b, const raster_vertex *restrict c,
                     const raster_texture *tex, uint32_t argb, unsigned flags)
{
    if (t->ops) { t->ops->triangle(t, a, b, c, tex, argb, flags); return; }
    float area = edge(a, b, c->x, c->y);
    if (!isfinite(area) || fabsf(area) < 1e-6f) return;
    float minx = fminf(a->x, fminf(b->x, c->x)), maxx = fmaxf(a->x, fmaxf(b->x, c->x));
    float miny = fminf(a->y, fminf(b->y, c->y)), maxy = fmaxf(a->y, fmaxf(b->y, c->y));
    if (maxx < 0 || minx >= t->w || maxy < 0 || miny >= t->h) return;
    int x0 = (int)fmaxf(0, floorf(minx)), x1 = (int)fminf((float)t->w - 1, ceilf(maxx));
    int y0 = (int)fmaxf(0, floorf(miny)), y1 = (int)fminf((float)t->h - 1, ceilf(maxy));
    if (x0 > x1 || y0 > y1) return;
    float inv = 1.0f / area;
    int paletted = tex && t->pal && tex->idx;
    int filtered = tex && t->bilinear && !paletted;
    int tw = tex ? tex->w : 0, th = tex ? tex->h : 0;
    if (tex && (tw <= 0 || th <= 0 || (!paletted && !tex->texels))) return;
    int xmask = (tw & (tw - 1)) == 0 ? tw - 1 : -1;
    int ymask = (th & (th - 1)) == 0 ? th - 1 : -1;
    /* attributes over w */
    float aw = t->orthographic ? 1.0f : a->iw, bw = t->orthographic ? 1.0f : b->iw, cw = t->orthographic ? 1.0f : c->iw;
    float au = a->u * aw, av = a->v * aw, bu = b->u * bw, bv = b->v * bw, cu = c->u * cw, cv = c->v * cw;
    /* Clip wide bounding boxes to conservative scanline spans, then retain the exact edge tests. */
    int wide = x1 - x0 >= 16 && fabsf(minx) < 524288 && fabsf(maxx) < 524288 &&
               fabsf(miny) < 524288 && fabsf(maxy) < 524288;
    double slope[3], side[3];
    const raster_vertex *vertices[4] = {a, b, c, a};
    if (wide) {
        for (int k = 0; k < 3; k++) {
            double dy = (double)vertices[k + 1]->y - vertices[k]->y;
            slope[k] = dy ? ((double)vertices[k + 1]->x - vertices[k]->x) / dy : 0;
            side[k] = dy * area;
        }
    }
    float *restrict depth = t->depth;
    uint32_t *restrict color = t->color;
    for (int y = y0; y <= y1; y++) {
        float py = (float)y + 0.5f;
        int first = x0, last = x1;
        if (wide) {
            double left = x0, right = x1;
            for (int k = 0; k < 3; k++) {
                double at = vertices[k]->x + (py - (double)vertices[k]->y) * slope[k];
                if (side[k] < 0 && at - 2 > left) left = at - 2;
                if (side[k] > 0 && at + 2 < right) right = at + 2;
            }
            if (left > right) continue;
            first = (int)left;
            last = (int)right;
        }
        for (int x = first; x <= last; x++) {
            float px = (float)x + 0.5f;
            float w0 = edge(b, c, px, py) * inv, w1 = edge(c, a, px, py) * inv, w2 = edge(a, b, px, py) * inv;
            if (w0 < 0 || w1 < 0 || w2 < 0) continue;
            float iw = w0 * a->iw + w1 * b->iw + w2 * c->iw;
            size_t o = (size_t)y * t->w + x;
            if (iw <= depth[o]) continue;
            uint32_t col;
            if (tex) {
                float w = t->orthographic ? 1.0f : iw;
                float u = (w0 * au + w1 * bu + w2 * cu) / w, v = (w0 * av + w1 * bv + w2 * cv) / w;
                if (filtered) {
                    /* The 3D look filters around the sample and wraps both neighboring texels. */
                    float fu = u * (float)tw - 0.5f, fv = v * (float)th - 0.5f;
                    int left = (int)floorf(fu), top = (int)floorf(fv);
                    float ax = fu - (float)left, ay = fv - (float)top;
                    int tx0 = wrap_texel(left, tw, xmask), ty0 = wrap_texel(top, th, ymask);
                    int tx1 = tx0 + 1 == tw ? 0 : tx0 + 1, ty1 = ty0 + 1 == th ? 0 : ty0 + 1;
                    const uint32_t *top_row = tex->texels + (size_t)ty0 * tw;
                    const uint32_t *bottom_row = tex->texels + (size_t)ty1 * tw;
                    uint32_t q[4] = {top_row[tx0], top_row[tx1], bottom_row[tx0], bottom_row[tx1]};
                    float wq[4] = {(1 - ax) * (1 - ay), ax * (1 - ay), (1 - ax) * ay, ax * ay};
                    col = 0;
                    for (int s = 0; s < 4; s++) {
                        int shift = s * 8;
                        float channel = 0.0f;
                        channel += wq[0] * (float)((q[0] >> shift) & 255);
                        channel += wq[1] * (float)((q[1] >> shift) & 255);
                        channel += wq[2] * (float)((q[2] >> shift) & 255);
                        channel += wq[3] * (float)((q[3] >> shift) & 255);
                        col |= (uint32_t)(channel + 0.5f) << shift;
                    }
                } else {
                    int tx = wrap_texel((int)floorf(u * (float)tw), tw, xmask);
                    int ty = wrap_texel((int)floorf(v * (float)th), th, ymask);
                    size_t sample = (size_t)ty * tw + tx;
                    if (paletted) {
                        /* I76DRAW interpolates the palette table index and skips color key 255. */
                        int row = 31 - (int)(w0 * a->lum + w1 * b->lum + w2 * c->lum);
                        if (row < 0) row = 0;
                        if (row > 31) row = 31;
                        uint8_t ix = tex->idx[sample];
                        if (ix == 0xff) continue;
                        const uint8_t *p = t->pal[t->luma ? t->luma[row * 256 + ix] : ix];
                        if (!(flags & RASTER_NO_WRITE)) depth[o] = iw;
                        color[o] = 0xff000000u | ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
                        continue;
                    }
                    col = tex->texels[sample];
                }
            } else {
                col = argb;
            }
            uint32_t al = tex ? col >> 24 : 255;
            if (al == 0) continue;
            if (!(flags & RASTER_NO_WRITE)) depth[o] = iw;
            uint32_t out = shade(col, w0 * a->r + w1 * b->r + w2 * c->r, w0 * a->g + w1 * b->g + w2 * c->g,
                                 w0 * a->b + w1 * b->b + w2 * c->b, w0 * a->fog + w1 * b->fog + w2 * c->fog, t->fog_rgb);
            if (al < 255) {
                /* the 3D look blends by the texel's alpha (HG's Direct3D plugin draws textured polygons with
                 * SRCALPHA / INVSRCALPHA, DX5DRAW 0x10004360 mode 8; the depth is written all the same) */
                uint32_t d = color[o], r = 0;
                for (int sh = 0; sh < 24; sh += 8) {
                    uint32_t sc = (out >> sh) & 255, dc = (d >> sh) & 255;
                    r |= ((sc * al + dc * (255 - al) + 127) / 255) << sh;
                }
                out = 0xff000000u | r;
            }
            color[o] = out;
        }
    }
}

void raster_triangle(raster_target *t, const raster_vertex *a, const raster_vertex *b, const raster_vertex *c,
                     const raster_texture *tex, uint32_t argb)
{
    triangle(t, a, b, c, tex, argb, 0);
}

void raster_overlay_triangle(raster_target *t, const raster_vertex *a, const raster_vertex *b, const raster_vertex *c,
                             const raster_texture *tex)
{
    triangle(t, a, b, c, tex, 0xffffffffu, RASTER_NO_WRITE);
}
