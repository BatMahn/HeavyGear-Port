/*
 * raster.h - the port's CPU triangle rasterizer: 32-bit colour, float depth, perspective-correct texture
 * coordinates and wrap addressing. The SOFTWARE look skips index 255. The 3D look blends by texel alpha
 * with either filter and skips fully transparent pixels.
 */
#ifndef HG_RASTER_H
#define HG_RASTER_H

#include <stdint.h>

struct raster_ops;
typedef struct raster_target {
    int       w, h;
    int       sample_scale;    /* samples per output pixel on each axis */
    uint32_t *color;    /* 0xAARRGGBB */
    float    *depth;    /* 1/w; larger = nearer */
    uint32_t  fog_rgb;  /* colour fog blends toward */
    /* SOFTWARE look: texel index -> luma row -> palette. NULL for the 3D look. */
    const uint8_t (*pal)[3];
    const uint8_t  *luma;      /* 32 rows x 256 (a TBL file) */
    int             bilinear;  /* 3D look: filter textures */
    int             orthographic; /* linearly interpolate texture coordinates */
    const struct raster_ops *ops;
    void *backend;
} raster_target;

typedef struct {
    int             w, h;
    const uint32_t *texels;   /* 0xAARRGGBB (3D look) */
    const uint8_t  *idx;      /* palette indices (SOFTWARE look, XEL); used when the target has a palette */
} raster_texture;

typedef struct {
    float x, y;       /* screen pixels */
    float iw;         /* 1 / clip w in perspective, linear near-to-far depth in the overhead map */
    float u, v;       /* texture coordinates (texture repeats per 1.0) */
    float r, g, b;    /* light, 1.0 = the texel as is (clamped at 1, as a modulated 8-bit vertex colour) */
    float fog;        /* visibility: 1 clear, 0 fully fogged */
    float lum;        /* SOFTWARE look: I76DRAW's table index, 0..31 (fractional; interpolated, truncated; TBL row 31 - it) */
} raster_vertex;

typedef struct { float dx, dy, origin; } raster_depth_plane;   /* inverse depth at an output sample's x and y */

enum { RASTER_NO_WRITE = 1, RASTER_NO_DEPTH = 2, RASTER_NEAREST = 4 };
typedef struct raster_ops {
    void (*triangle)(raster_target *, const raster_vertex *, const raster_vertex *, const raster_vertex *,
                     const raster_texture *, uint32_t color, unsigned flags);
    void (*clear)(raster_target *, uint32_t color, int depth_only);
    void (*shadow)(raster_target *, const raster_vertex *, const raster_vertex *, const raster_vertex *,
                   const raster_depth_plane *, int opaque);
} raster_ops;

int  raster_init(raster_target *t, int w, int h);
void raster_free(raster_target *t);
/* Resolve an even-width, even-height scene of opaque pixels to half size on each axis. */
void raster_resolve_4x(const raster_target *t, uint32_t *color);
void raster_clear(raster_target *t, uint32_t color);
void raster_clear_depth(raster_target *t);
/* A GPU outline segment in screen coordinates. Endpoints carry inverse depth. */
void raster_gpu_line(raster_target *t, const raster_vertex *a, const raster_vertex *b,
                     float width, uint32_t color, unsigned flags);
/* Blend an illuminated surface over its base without modifying depth. */
void raster_overlay_triangle(raster_target *t, const raster_vertex *a, const raster_vertex *b, const raster_vertex *c,
                             const raster_texture *tex);
/* tex NULL: flat colour (argb) */
void raster_triangle(raster_target *t, const raster_vertex *a, const raster_vertex *b, const raster_vertex *c,
                     const raster_texture *tex, uint32_t argb);
/* Projected black shadows use a common plane depth so adjacent faces cannot darken the same sample twice. */
void raster_shadow_triangle(raster_target *t, const raster_vertex *a, const raster_vertex *b, const raster_vertex *c,
                            const raster_depth_plane *plane, int opaque);

#endif
