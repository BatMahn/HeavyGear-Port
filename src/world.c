#include "world.h"
#include "anim.h"
#include "bwd.h"

#include "skygnd.h"
#include "tex.h"
#include "wtb.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PI_F 3.14159265f

typedef struct {
    char           name[33];
    int            ok;
    raster_texture rt;      /* the 3D look's (TEX); rt.texels NULL when there's no TEX */
    raster_texture srt;     /* the SOFTWARE look's (XEL, at its own size); srt.idx NULL when there's no XEL */
    raster_texture flat_effect;   /* the optional WG XEL for a WX effect when textures are disabled */
    int            tried_flat_effect;
    uint32_t      *px;
    uint8_t       *xel;
    uint8_t       *flat_xel;
} tex_entry;

typedef struct {
    int      n;
    uint16_t idx[WTB_MAX_POLY];
    float    nx, ny, nz;
    int      tex;      /* tex_entry index or -1 */
    int      anim;     /* an animated material (MLT type 3): its world anim index, -1 none */
    int      seq;      /* MLT type 3 (an animated sequence, even of one frame): drawn unlit (draw kind 0x3000) */
    int      flat_band; /* palette ramp for Textures Off, -1 for colors and effects */
    uint32_t color;    /* when untextured */
    int      word;     /* MLT types 0 / 1 / 4: draw word (0x100c5e73), or -1 for other materials */
} mesh_poly;

/* an MLT type 3 sequence: frames first..last, each shown 0xb5 / divisor ticks (0x100bef4c) */
typedef struct {
    char  key[40]; int n; int tex[64]; float ticks_per_frame;
    int   lead;    /* the effect instance that last restarted the sequence (all of a type share it), -1 none */
} world_anim;

typedef struct {
    char        name[11];
    float       sc[3];      /* the OBJ's scale baked into the vertices (0x100c5b46 -> ReadWTB 0x100c5e73) */
    int         ok;
    int         nverts, npolys;
    wtb_vertex *v;
    mesh_poly  *p;
    float       min[3], max[3];
    float       centre[3], radius, ray_extent2;
} mesh;

typedef struct {
    float x, y, z, u, v, lr, lg, lb, f, lum;
    float flash;      /* local contribution cached per transformed vertex */
    int intensity;    /* unscaled lighting cached on the first polygon that visits this vertex */
} vview;

#define MAX_LOD 10

enum { MOTION_NONE, MOTION_POLYGONS, MOTION_BOX };

typedef struct {
    int   mesh;
    int   lod_mesh[MAX_LOD];   /* SDF detail levels (mesh index or -1); lod_mesh[0] = mesh */
    float lod_dist[MAX_LOD];   /* switch distance of each level (SDF +0x14c + n*4) */
    int   nlod;
    float x, y, z;
    float rs, rc;      /* yaw sin / cos */
    int   ground;
    int   hidden;
    int   wreck_parts;  /* additional meshes immediately after this instance */
    int   fx;          /* an effect (world_add_effect): turned to face the camera, its animation from fx_age */
    float fx_age;      /* ticks since the effect started */
    int   fx_seq;      /* its sequence: 1 looping, 2 one pass then frame 0, 0 stopped (frame 0) */
    int   solid;       /* a mission object that stops shells (world_ray) */
    int   motion_shape;   /* scenery used by the movement query, independent of the shell hit test */
    const mission_obj *colour_task;
    uint8_t map_colour;  /* 0x10089416: palette index of the object's satellite outlines */
    uint8_t vision_colour;   /* 0x10026788: palette index of its low-light surfaces */
    uint8_t damage_light;    /* the damage nibble of a detached mesh (0x10026610) */
    int   vehicle;
    int   discarded_part;   /* network wreckage whose instance can be reused after the effect hides it */
    int   has_m;       /* a full turn (debris): m, rows of model -> world, instead of the yaw */
    float m[9];
    int   close;       /* drawn with the near plane at 8 (the player's own arm in the cockpit, 0x10090d53) */
} instance;

#define WORLD_LIGHTS 0x100
#define WORLD_FLASHES 32

struct world {
    hg_archive *a;
    float       near_z;   /* the view's near plane (camera +0x3c, world_set_near); 0: the 640-wide view's */
    mission     m;
    mesh       *meshes;  int nmeshes;
    tex_entry  *texs;    int ntexs, missing;
    world_anim *anims;   int nanims;
    vview      *draw_vertices;
    int         draw_capacity;
    instance   *inst;    int ninst, inst_capacity, nground;
    int         has_animated_objects;
    int        *obj_inst;         /* mission obj slot -> instance, -1 none */
    float       gmin[3], gmax[3];
    skygnd      sky;
    uint8_t     pal[256][3], normal_pal[256][3], flat_pal[256][3], ir_pal[256][3];
    int         ir_loaded, ir_blend, infrared;
    int         d3d_grey;         /* 3D look: DX5DRAW's grey vertex shade (d3d_shade); 0: the coloured light sums (3DFX / PowerVR) */
    int         horizon_tex;      /* tex_entry index or -1 */
    int         sw_horizon_tex;   /* SOFTWARE look: horizontexture */
    int         sky_tex;          /* 3D look: skytexture (the cloud layer) */
    int         no_textures, no_sky, no_filter;    /* B64's graphics options */
    /* the point lights (0x1004b089: a pool of 0x100 records of 0x4c bytes at 0x107c2fa0, a list 0x10138d14 in the
     * order they're taken): +0x14 the world position, +0x3c the radius, +0x44 the life, +0x48 the age */
    struct { int on; float x, y, z, radius; int life, age; } light[WORLD_LIGHTS];
    int         light_order[WORLD_LIGHTS], nlight;
    struct { float x, y, z; int ticks, life; } flashes[WORLD_FLASHES];
    int nflash;
    int         dyn_lights;          /* 0x10118194 (1 at load; hgsnd.cfg +0x2c, 0x10086a8e -> 0x1004b2c4) */
    float       scene_ticks;      /* whole simulation ticks for mission object tasks */
    float       sky_ticks;        /* 5 ms ticks since the start, for the cloud layer's drift */
    uint8_t    *luma;             /* the mission's LTBL table (32 x 256), NULL if none */
    int         software;         /* 1: SOFTWARE look */
    /* shots in flight (world_set_shots): each kind's model (HGBT) and a pool of its instances */
    char        shot_model[WORLD_SHOT_KINDS][17];
    int         shot_cap[WORLD_SHOT_KINDS];
    int        *shot_pool[WORLD_SHOT_KINDS];
    int         shot_npool[WORLD_SHOT_KINDS];
    int         shot_loaded;
};

static int load_anim(world *w, const mlt_entry *me);

/* DX5DRAW (0x10005a29) packs the TEX palette into ARGB4444 before texture filtering.
 * Replicate the nibbles for the CPU and GPU renderers' 8-bit channels. */
static int load_texture(world *w, const char *name)
{
    for (int i = 0; i < w->ntexs; i++)
        if (!strcmp(w->texs[i].name, name)) return w->texs[i].ok ? i : -1;
    tex_entry *grown = realloc(w->texs, (size_t)(w->ntexs + 1) * sizeof *w->texs);
    if (!grown) return -1;
    w->texs = grown;
    tex_entry *e = &w->texs[w->ntexs];
    memset(e, 0, sizeof *e);
    snprintf(e->name, sizeof e->name, "%s", name);
    size_t len;
    uint8_t *d = hga_load(w->a, name, "TEX", &len, NULL);
    hg_texture t;
    if (d && !tex_parse_tex(d, len, &t)) {
        size_t count = (size_t)t.w * t.h;
        e->px = malloc(count * sizeof *e->px);
        if (e->px) {
            uint32_t palette[256];
            for (int i = 0; i < 256; i++) {
                const uint8_t *p = t.pal[i];
                uint32_t alpha = (15u - (p[3] >> 4)) * 17u;
                uint32_t red = (p[2] >> 4) * 17u;
                uint32_t green = (p[1] >> 4) * 17u;
                uint32_t blue = (p[0] >> 4) * 17u;
                palette[i] = alpha << 24 | red << 16 | green << 8 | blue;
            }
            for (size_t i = 0; i < count; i++) e->px[i] = palette[t.idx[i]];
            e->rt.w = t.w; e->rt.h = t.h; e->rt.texels = e->px;
        }
        tex_free(&t);
    }
    free(d);
    /* The software renderer loads the XEL of the name (0x100021e1 / 0x1000189d: type "XEL", 0x1011fd48), whatever its
     * size; a polygon whose texture has none isn't drawn (0x100012c5 / 0x10001513 give up on a NULL texture). */
    size_t xl;
    uint8_t *xd = hga_load(w->a, name, "XEL", &xl, NULL);
    hg_texture x;
    if (xd && !tex_parse_xel(xd, xl, &x)) {
        e->xel = x.idx;
        e->srt.w = x.w; e->srt.h = x.h; e->srt.idx = e->xel;
    }
    free(xd);
    e->ok = e->px || e->xel;
    if (!e->px) w->missing++;
    w->ntexs++;
    return e->ok ? w->ntexs - 1 : -1;
}

static const raster_texture *software_texture(world *w, int index)
{
    tex_entry *e = &w->texs[index];
    if (w->no_textures && toupper((unsigned char)e->name[0]) == 'W' && toupper((unsigned char)e->name[1]) == 'X') {
        /* 0x100018cf substitutes WG for WX with the texture draw flags set. Stock WG variants are XELs. */
        if (!e->tried_flat_effect) {
            e->tried_flat_effect = 1;
            char name[sizeof e->name];
            snprintf(name, sizeof name, "%s", e->name);
            name[1] = 'G';
            size_t len;
            uint8_t *d = hga_load(w->a, name, "XEL", &len, NULL);
            hg_texture x;
            if (d && !tex_parse_xel(d, len, &x)) {
                e->flat_xel = x.idx;
                e->flat_effect = (raster_texture){.w = x.w, .h = x.h, .idx = e->flat_xel};
            }
            free(d);
        }
        if (e->flat_xel) return &e->flat_effect;
    }
    return e->xel ? &e->srt : NULL;
}

static int load_mesh_s(world *w, const char *name, const float sc[3]);
static int load_mesh(world *w, const char *name)
{
    static const float one[3] = {1, 1, 1};
    return load_mesh_s(w, name, one);
}

/* a model at a scale: the OBJ's scale (+6 x3, i32; 0 read as 1, 0x100c5b46) multiplies its vertices as the
 * reader builds the model (x * scale + 0), normals as they are */
static int load_mesh_s(world *w, const char *name, const float sc[3])
{
    for (int i = 0; i < w->nmeshes; i++)
        if (!strcmp(w->meshes[i].name, name) && w->meshes[i].sc[0] == sc[0] && w->meshes[i].sc[1] == sc[1] &&
            w->meshes[i].sc[2] == sc[2]) return w->meshes[i].ok ? i : -1;
    mesh *grown = realloc(w->meshes, (size_t)(w->nmeshes + 1) * sizeof *w->meshes);
    if (!grown) return -1;
    w->meshes = grown;
    mesh *ms = &w->meshes[w->nmeshes++];
    memset(ms, 0, sizeof *ms);
    snprintf(ms->name, sizeof ms->name, "%s", name);
    for (int k = 0; k < 3; k++) ms->sc[k] = sc[k];
    size_t len;
    uint8_t *d = hga_load(w->a, name, "WTB", &len, NULL);
    wtb_model m;
    if (!d || wtb_parse(d, len, &m)) { free(d); return -1; }
    free(d);
    /* The unused M27_GRND record references 45 DOS-layout TL1MBA* tiles. Mission 27 loads M26_GRND instead.
     * The original HG loader uses a different layout and fails the geometry checksum for those DOS tiles. */
    if (m.count && m.obj[0].legacy) { wtb_free(&m); return -1; }
    /* the record's first object: the reader (0x100c5e01 -> 0x100c5e73) builds a model from the object at its
     * cursor, and the model loaders call it once (osatante is the one record of several objects; its others are
     * the oa / oc / o_ models of the same name, which have records of their own) */
    int nobj = m.count > 1 ? 1 : m.count;
    int nv = 0, np = 0;
    for (int i = 0; i < nobj; i++) { nv += m.obj[i].nverts; np += m.obj[i].npolys; }
    ms->v = malloc((size_t)(nv ? nv : 1) * sizeof *ms->v);
    ms->p = malloc((size_t)(np ? np : 1) * sizeof *ms->p);
    if (!ms->v || !ms->p) { wtb_free(&m); return -1; }
    for (int k = 0; k < 3; k++) { ms->min[k] = 1e30f; ms->max[k] = -1e30f; }
    int vb = 0;
    for (int i = 0; i < nobj; i++) {
        wtb_object *o = &m.obj[i];
        for (int j = 0; j < o->nverts; j++) {
            wtb_vertex *v = &ms->v[ms->nverts++];
            *v = o->v[j];
            v->x *= sc[0]; v->y *= sc[1]; v->z *= sc[2];
            float c[3] = {v->x, v->y, v->z};
            for (int k = 0; k < 3; k++) { if (c[k] < ms->min[k]) ms->min[k] = c[k]; if (c[k] > ms->max[k]) ms->max[k] = c[k]; }
        }
        for (int j = 0; j < o->npolys; j++) {
            wtb_poly *g = &o->p[j];
            mesh_poly *q = &ms->p[ms->npolys++];
            *q = (mesh_poly){.tex = -1, .anim = -1, .flat_band = -1, .color = 0xff808080u, .word = -1};
            q->n = g->n;
            for (int k = 0; k < g->n; k++) q->idx[k] = (uint16_t)(g->idx[k] + vb);
            q->nx = g->nx; q->ny = g->ny; q->nz = g->nz;
            /* label (upper-cased, 0x100ea690) -> TLT -> key -> MLT[key] -> texture = MLT name (+0x20, 0x100bef4c).
             * MLT types 0, 1, 4 are untextured (colour); 3 is an animated sequence (first frame drawn for now). */
            const tlt_entry *te = o->legacy ? NULL : material_find_label(&w->m.mat, g->label);
            const mlt_entry *me = te ? material_find_texture(&w->m.mat, te->texture) : NULL;
            if (me) {
                q->color = 0xff000000u | ((uint32_t)me->rgb[0] << 16) | ((uint32_t)me->rgb[1] << 8) | me->rgb[2];
                if (me->type == 0 || me->type == 1 || me->type == 4)
                    q->word = (uint16_t)(me->type << 12 | (me->p44 & 15) << 8 | (me->p48 & 15) << 4);
                if (me->type != 0 && me->type != 1 && me->type != 4) {
                    char nm[40];
                    if (me->type == 3) snprintf(nm, sizeof nm, "%s%s%u", me->name, me->p4c < 10 ? "0" : "", me->p4c);
                    else snprintf(nm, sizeof nm, "%s", me->name);
                    q->tex = load_texture(w, nm);
                    if (me->type == 3) q->anim = load_anim(w, me);
                    q->seq = me->type == 3;
                    if (!q->seq) q->flat_band = (int)(me->p44 & 15) << 4;
                }
            }
        }
        vb += o->nverts;
    }
    float ray_extent = 0, radius2 = 0;
    for (int k = 0; k < 3; k++) {
        ms->centre[k] = (ms->min[k] + ms->max[k]) * 0.5f;
        ray_extent = fmaxf(ray_extent, fmaxf(fabsf(ms->min[k]), fabsf(ms->max[k])));
    }
    ray_extent *= 1.7321f;
    ms->ray_extent2 = ray_extent * ray_extent;
    for (int j = 0; j < ms->nverts; j++) {
        float dx = ms->v[j].x - ms->centre[0], dy = ms->v[j].y - ms->centre[1], dz = ms->v[j].z - ms->centre[2];
        radius2 = fmaxf(radius2, dx * dx + dy * dy + dz * dz);
    }
    ms->radius = sqrtf(radius2);
    wtb_free(&m);
    ms->ok = 1;
    return w->nmeshes - 1;
}

/* every frame of an MLT type 3 sequence (0x100bef4c: name + the frame number, zero-padded below 10) */
static int load_anim(world *w, const mlt_entry *me)
{
    for (int i = 0; i < w->nanims; i++) if (!strcmp(w->anims[i].key, me->name)) return i;
    world_anim *na = realloc(w->anims, (size_t)(w->nanims + 1) * sizeof *na);
    if (!na) return -1;
    w->anims = na;
    world_anim *a = &w->anims[w->nanims];
    memset(a, 0, sizeof *a);
    snprintf(a->key, sizeof a->key, "%s", me->name);
    a->lead = -1;
    /* at most 0x20 frames (0x10836d20: 0x380 bytes a record, 0x1c a frame; 0x10001725 steps them & 0x1f) */
    for (uint32_t f = me->p4c; f <= me->p50 && a->n < 32; f++) {
        char nm[40];
        snprintf(nm, sizeof nm, "%s%s%u", me->name, f < 10 ? "0" : "", f);
        a->tex[a->n++] = load_texture(w, nm);
    }
    /* a frame every 0xb5 / rate ticks, in whole ticks (0x100bef4c: 0xb5 / +0x54, integer division) */
    a->ticks_per_frame = me->p54 > 0 ? (float)(0xb5 / me->p54) : (float)0xb5;
    if (a->ticks_per_frame < 1.0f) a->ticks_per_frame = 1.0f;
    return w->nanims++;
}

static void rotate_ground_vector(const instance *in, float x, float y, float z, float out[3])
{
    if (in->has_m) {
        for (int k = 0; k < 3; k++)
            out[k] = in->m[3 * k] * x + in->m[3 * k + 1] * y + in->m[3 * k + 2] * z;
    } else {
        out[0] = in->rc * x + in->rs * z;
        out[1] = y;
        out[2] = in->rc * z - in->rs * x;
    }
}

static void ground_vertex(const instance *in, const wtb_vertex *v, float out[3])
{
    rotate_ground_vector(in, v->x, v->y, v->z, out);
    out[0] += in->x;
    out[1] += in->y;
    out[2] += in->z;
}

/* 0x10024135 computes the extrema of the posed vertices in world coordinates. */
static void object_world_bounds(const instance *in, const mesh *ms, float lo[3], float hi[3])
{
    if (!in->has_m && in->rs == 0 && in->rc == 1) {
        const float pos[3] = {in->x, in->y, in->z};
        for (int k = 0; k < 3; k++) {
            lo[k] = ms->min[k] + pos[k];
            hi[k] = ms->max[k] + pos[k];
        }
        return;
    }
    for (int k = 0; k < 3; k++) { lo[k] = INFINITY; hi[k] = -INFINITY; }
    for (int i = 0; i < ms->nverts; i++) {
        float point[3];
        ground_vertex(in, &ms->v[i], point);
        for (int k = 0; k < 3; k++) {
            lo[k] = fminf(lo[k], point[k]);
            hi[k] = fmaxf(hi[k], point[k]);
        }
    }
}

static void ground_bounds(const instance *in, const mesh *ms, float lo[3], float hi[3])
{
    const float offset[3] = {in->x, in->y, in->z};
    if (!in->has_m && in->rs == 0 && in->rc == 1) {
        for (int k = 0; k < 3; k++) { lo[k] = ms->min[k] + offset[k]; hi[k] = ms->max[k] + offset[k]; }
    } else {
        float centre[3];
        rotate_ground_vector(in, ms->centre[0], ms->centre[1], ms->centre[2], centre);
        for (int k = 0; k < 3; k++) {
            lo[k] = centre[k] + offset[k] - ms->radius;
            hi[k] = centre[k] + offset[k] + ms->radius;
        }
    }
}

/* The highest terrain triangle under the point, in the same coordinates used to draw it. */
static float ground_at(const world *w, float x, float z, int *found, float normal[3], int geometric_normal)
{
    float best = -1e30f;
    if (normal) { normal[0] = 0; normal[1] = 1; normal[2] = 0; }
    for (int i = 0; i < w->nground; i++) {
        const instance *in = &w->inst[i];
        const mesh *ms = &w->meshes[in->mesh];
        float qx = x, qz = z, height_offset = 0;
        if (in->has_m) {
            float lo[3], hi[3];
            ground_bounds(in, ms, lo, hi);
            if (x < lo[0] || x > hi[0] || z < lo[2] || z > hi[2]) continue;
        } else {
            /* A yaw or translation preserves vertical rays. Query the vertices in mesh coordinates. */
            qx = x - in->x;
            qz = z - in->z;
            if (in->rs != 0 || in->rc != 1) {
                float dx = qx;
                qx = in->rc * dx - in->rs * qz;
                qz = in->rs * dx + in->rc * qz;
            }
            height_offset = in->y;
            if (qx < ms->min[0] || qx > ms->max[0] || qz < ms->min[2] || qz > ms->max[2]) continue;
        }
        for (int j = 0; j < ms->npolys; j++) {
            const mesh_poly *q = &ms->p[j];
            const wtb_vertex *v = &ms->v[q->idx[0]];
            float a[3] = {v->x, v->y, v->z};
            if (in->has_m) ground_vertex(in, v, a);
            for (int k = 1; k + 1 < q->n; k++) {
                const wtb_vertex *v1 = &ms->v[q->idx[k]], *v2 = &ms->v[q->idx[k + 1]];
                float b[3] = {v1->x, v1->y, v1->z}, c[3] = {v2->x, v2->y, v2->z};
                if (in->has_m) {
                    ground_vertex(in, v1, b);
                    ground_vertex(in, v2, c);
                }
                float bx = b[0] - a[0], bz = b[2] - a[2], cx = c[0] - a[0], cz = c[2] - a[2];
                float d = bx * cz - cx * bz;
                if (fabsf(d) < 1e-6f) continue;
                float u = ((qx - a[0]) * cz - cx * (qz - a[2])) / d;
                float vfrac = (bx * (qz - a[2]) - (qx - a[0]) * bz) / d;
                if (u < 0 || vfrac < 0 || u + vfrac > 1) continue;
                float by = b[1] - a[1], cy = c[1] - a[1], h = a[1] + u * by + vfrac * cy + height_offset;
                if (!(h > best)) continue;
                best = h;
                if (!normal) continue;
                if (geometric_normal) {
                    float nx = by * cz - bz * cy, ny = -d, nz = bx * cy - by * cx;
                    float length = sqrtf(nx * nx + ny * ny + nz * nz);
                    if (ny < 0) length = -length;
                    if (in->has_m) {
                        normal[0] = nx / length; normal[1] = ny / length; normal[2] = nz / length;
                    } else rotate_ground_vector(in, nx / length, ny / length, nz / length, normal);
                } else rotate_ground_vector(in, q->nx, q->ny, q->nz, normal);
            }
        }
    }
    if (found) *found = best > -1e29f;
    return best > -1e29f ? best : 0.0f;
}

float world_ground_height_n(const world *w, float x, float z, int *found, float n[3])
{
    return ground_at(w, x, z, found, n, 1);
}

float world_ground_height(const world *w, float x, float z, int *found)
{
    return ground_at(w, x, z, found, NULL, 0);
}

/* 0x1006f4ee: the angle (degrees) of (b, a) from b's axis toward a's: atan2(a, b) */
static float atan2deg(float a, float b)
{
    return atan2f(a, b) * 180.0f / 3.14159265f;
}

/* The SDF (0x1009e05f) lists up to ten names at +0x0c + n*0x20.
 * For o_ and oa models the entries are detail levels, with switch distances at +0x14c + n*4. */
static void load_lods(world *w, instance *in, const char *model, const float sc[3])
{
    in->nlod = 1;
    in->lod_mesh[0] = in->mesh;
    in->lod_dist[0] = 0;
    if (model[0] != 'o' || model[1] == 'c') return;
    size_t len;
    uint8_t *d = hga_load(w->a, model, "SDF", &len, NULL);
    if (!d || len < 0x14c + 4 * MAX_LOD) { free(d); return; }
    {
        uint32_t u = (uint32_t)d[0x14c] | ((uint32_t)d[0x14d] << 8) | ((uint32_t)d[0x14e] << 16) | ((uint32_t)d[0x14f] << 24);
        memcpy(&in->lod_dist[0], &u, 4);
    }
    for (int n = 1; n < MAX_LOD; n++) {
        char nm[33];
        memcpy(nm, d + 0x0c + n * 0x20, 32);
        nm[32] = 0;
        if (!nm[0]) break;
        for (char *c = nm; *c; c++) if (*c >= 'A' && *c <= 'Z') *c = (char)(*c - 'A' + 'a');
        int mi = load_mesh_s(w, nm, sc);
        float dist;
        uint32_t u = (uint32_t)d[0x14c + n * 4] | ((uint32_t)d[0x14d + n * 4] << 8) | ((uint32_t)d[0x14e + n * 4] << 16) |
                     ((uint32_t)d[0x14f + n * 4] << 24);
        memcpy(&dist, &u, 4);
        in->lod_mesh[in->nlod] = mi;
        in->lod_dist[in->nlod] = dist;
        in->nlod++;
    }
    free(d);
}

/* A GT structure's replacement OBJ (its 'oa' remains) is flagged hidden (0x800) when the GT is read (0x1009d8f2) and
 * shown in the structure's place when it is destroyed (0x1009d97e); children follow their parent's visibility
 * (0x1009dc4d). */
static int obj_hidden_at_start(const mission *m, int i)
{
    for (int t = 0; t < m->ntgt; t++)
        if (m->tgt[t].alt == i) return 1;
    return 0;
}

static instance *append_instance(world *w)
{
    if (w->ninst == w->inst_capacity) {
        int capacity = w->inst_capacity + w->inst_capacity / 2 + 1;
        instance *grown = realloc(w->inst, (size_t)capacity * sizeof *grown);
        if (!grown) return NULL;
        w->inst = grown;
        w->inst_capacity = capacity;
    }
    instance *in = &w->inst[w->ninst++];
    *in = (instance){0};
    return in;
}

/* 0x1009e0e0 loads the oc SDF meshes. For an attached OBJ, 0x1009e673 places
 * each extra mesh under the same parent at the same pose with model flags 0x50. */
static int load_wreck_parts(world *w, int id, const char *model, const float scale[3])
{
    size_t len;
    uint8_t *d = hga_load(w->a, model, "SDF", &len, NULL);
    if (!d) return 0;
    instance pose = w->inst[id];
    pose.nlod = pose.solid = 0;
    pose.motion_shape = MOTION_NONE;
    for (int n = 1; n < MAX_LOD && len >= 0x0c + (n + 1) * 0x20u; n++) {
        char name[33];
        memcpy(name, d + 0x0c + n * 0x20, 32);
        name[32] = 0;
        if (!name[0]) break;
        for (char *c = name; *c; c++) *c = (char)tolower((unsigned char)*c);
        int mi = load_mesh_s(w, name, scale);
        if (mi < 0) continue;
        instance *in = append_instance(w);
        if (!in) { free(d); return -1; }
        *in = pose;
        in->mesh = mi;
        w->inst[id].wreck_parts++;
    }
    free(d);
    return 0;
}

static void set_scene_pose(instance *in, const mission_obj *o)
{
    in->x = o->x; in->y = o->y; in->z = o->z;
    const float *m = o->m;
    /* Yaw alone keeps the fast path. Pitch and roll use the complete instance matrix. */
    in->has_m = fabsf(m[1]) > 1e-5f || fabsf(m[3]) > 1e-5f || fabsf(m[4] - 1.0f) > 1e-5f ||
                fabsf(m[5]) > 1e-5f || fabsf(m[7]) > 1e-5f;
    if (in->has_m) memcpy(in->m, m, sizeof in->m);
    float length = hypotf(m[2], m[0]);
    in->rs = length > 1e-6f ? m[2] / length : 0.0f;
    in->rc = length > 1e-6f ? m[0] / length : 1.0f;
}

static void update_scene_objects(world *w, float ticks, float elapsed);

static int load_palette(hg_archive *a, const char *name, uint8_t dst[256][3])
{
    if (!name[0]) return 0;
    size_t len;
    uint8_t *data = hga_load(a, name, "COL", &len, NULL);
    int valid = data && len >= 768;
    if (valid)
        for (int i = 0; i < 256; i++)
            for (int k = 0; k < 3; k++) dst[i][k] = (uint8_t)((data[i * 3 + k] << 2) | (data[i * 3 + k] >> 4));
    free(data);
    return valid;
}

world *world_load_mode(hg_archive *a, const char *mission_name, int flags, char *err, size_t errlen)
{
    world *w = calloc(1, sizeof *w);
    if (!w) { snprintf(err, errlen, "Could not allocate mission state"); return NULL; }
    w->d3d_grey = 1;
    w->dyn_lights = 1;
    w->a = a;
    if (mission_load_mode(&w->m, a, mission_name, flags, err, errlen)) { free(w); return NULL; }
    for (int k = 0; k < 3; k++) { w->gmin[k] = 1e30f; w->gmax[k] = -1e30f; }
    w->inst_capacity = w->m.nobj ? w->m.nobj : 1;
    w->inst = malloc((size_t)w->inst_capacity * sizeof *w->inst);
    w->obj_inst = malloc((size_t)(w->m.nobj ? w->m.nobj : 1) * sizeof *w->obj_inst);
    if (!w->inst || !w->obj_inst) {
        snprintf(err, errlen, "Could not allocate mission objects");
        world_free(w);
        return NULL;
    }
    for (int i = 0; i < w->m.nobj; i++) w->obj_inst[i] = -1;
    for (int pass = 0; pass < 2; pass++) {   /* ground first, so objects can be dropped onto it */
        for (int i = 0; i < w->m.nobj; i++) {
            mission_obj *o = &w->m.obj[i];
            if (o->ground != (pass == 0)) continue;
            o->oy_world = o->y;
            if (o->child && o->parent >= 0) {
                /* under its parent's node: follows the parent where it was stood (mission.c) */
                const mission_obj *p = &w->m.obj[o->parent];
                float dy = p->y - p->oy_world;
                o->y += dy;
            } else if (o->in_block && o->y < 0.0f) {
                /* 0x1009de8e (instancing a block object): below y 0 it stands on the ground at its x, z
                 * (0x10022591) */
                int f;
                float n[3];
                float h = ground_at(w, o->x, o->z, &f, n, 0);
                if (f) o->y = h;
                /* a boulder (its name holds "BOLD", strstr after 0x100a2bc9 upper-cases it) is turned to the
                 * ground's slope: 0x10051fb0 order 2 with x = 90 - atan2(ny, nz), y its own yaw (OBJ rot y),
                 * z = atan2(ny, nx) - 90, (nx, ny, nz) the ground polygon's normal; this replaces its turn (the
                 * block's too) */
                char up[11];
                for (int k = 0; k < 11; k++) up[k] = (char)toupper((unsigned char)o->model[k]);
                if (f && strstr(up, "BOLD")) {
                    const float d = 3.14159265f / 180.0f;
                    float ax = (90.0f - atan2deg(n[1], n[2])) * d, ay = o->rot[1] * d, az = (atan2deg(n[1], n[0]) - 90.0f) * d;
                    float cx = cosf(ax), sx = sinf(ax), cy = cosf(ay), sy = sinf(ay), cz = cosf(az), sz = sinf(az);
                    float *m = o->m;
                    m[0] = cz * cy; m[3] = cx * cy * sz + sx * sy; m[6] = cy * sz * sx - cx * sy;
                    m[1] = -sz;     m[4] = cz * cx;                m[7] = cz * sx;
                    /* the third column: the first two's cross product (0x10051a6c mode 2) */
                    m[2] = m[3] * m[7] - m[6] * m[4];
                    m[5] = m[6] * m[1] - m[0] * m[7];
                    m[8] = m[0] * m[4] - m[3] * m[1];
                }
            }
            if (!o->ground && o->parent >= 0) o->animated |= w->m.obj[o->parent].animated;
            if (!o->ground && o->animated) {
                if (o->parent < 0) memcpy(o->lm, o->m, sizeof o->lm);
                w->has_animated_objects = 1;
            }
            /* hidden: a GT's replacement, or under a hidden parent (0x1009dc4d) */
            o->hidden = obj_hidden_at_start(&w->m, i) || (o->parent >= 0 && w->m.obj[o->parent].hidden);
            int wreck_parts = o->model[0] == 'o' && o->model[1] == 'c';
            int mi = load_mesh_s(w, o->model, o->scale);
            if (mi < 0) continue;
            int id = w->ninst;
            instance *in = append_instance(w);
            if (!in) goto no_instances;
            w->obj_inst[i] = id;
            in->mesh = mi;
            in->hidden = o->hidden;
            load_lods(w, in, o->model, o->scale);
            set_scene_pose(in, o);
            if (o->colour_count) in->colour_task = o;
            in->ground = o->ground;
            in->solid = !o->ground && !wreck_parts;
            if (in->solid && o->kind != 6 && !(o->flags & 0x100) && (o->flags & 0xf0) != 0x50)
                in->motion_shape = o->kind == 0 || o->kind == 1 ? MOTION_BOX : MOTION_POLYGONS;
            in->map_colour = 1;
            if (o->ground) {
                w->nground++;
                float lo[3], hi[3];
                ground_bounds(in, &w->meshes[mi], lo, hi);
                for (int k = 0; k < 3; k++) {
                    if (lo[k] < w->gmin[k]) w->gmin[k] = lo[k];
                    if (hi[k] > w->gmax[k]) w->gmax[k] = hi[k];
                }
            } else if (wreck_parts && o->parent >= 0 && load_wreck_parts(w, id, o->model, o->scale) < 0) {
                goto no_instances;
            }
        }
    }
    for (int i = 0; i < w->m.ntgt; i++) {
        const mission_target *g = &w->m.tgt[i];
        const int side = g->team >= 0 && g->team < 64 ? w->m.team_side[g->team] : 2;
        world_map_side(w, world_obj_instance(w, g->obj), side, 1);
        world_map_side(w, world_obj_instance(w, g->alt), side, 1);
    }
    /* palette: the PALG slot for the starting time of day (mission.c, 0x10030611 / 0x10110060) */
    snprintf(w->sky.hardwarehorizon, sizeof w->sky.hardwarehorizon, "%s", "");
    w->horizon_tex = -1;
    load_palette(a, w->m.palette, w->normal_pal);
    /* Textures Off uses PALG's last slot for all times of day (0x100c1558). */
    if (!load_palette(a, w->m.pal_names[19], w->flat_pal))
        memcpy(w->flat_pal, w->normal_pal, sizeof w->flat_pal);
    memcpy(w->pal, w->normal_pal, sizeof w->pal);
    w->ir_loaded = load_palette(a, w->m.pal_names[12], w->ir_pal);
    /* the luma table named by the ART record's LTBL chunk */
    w->luma = NULL;
    if (w->m.luma[0]) {
        size_t len;
        uint8_t *d = hga_load(a, w->m.luma, "TBL", &len, NULL);
        if (d && len >= 32 * 256) w->luma = d; else free(d);
    }
    w->sw_horizon_tex = -1;
    w->sky_tex = -1;
    update_scene_objects(w, 0, 0);
    return w;

no_instances:
    snprintf(err, errlen, "Could not allocate mission objects");
    world_free(w);
    return NULL;
}

world *world_load(hg_archive *a, const char *mission_name, char *err, size_t errlen)
{
    return world_load_mode(a, mission_name, 0, err, errlen);
}

int world_set_skygnd(world *w, const char *path)
{
    if (skygnd_load(path, w->m.scn, &w->sky)) return -1;
    if (w->sky.hardwarehorizon[0]) w->horizon_tex = load_texture(w, w->sky.hardwarehorizon);
    w->sw_horizon_tex = w->sky.horizontexture[0] ? load_texture(w, w->sky.horizontexture) : -1;
    w->sky_tex = w->sky.skytexture[0] ? load_texture(w, w->sky.skytexture) : -1;
    return 0;
}

const uint8_t (*world_palette(const world *w))[3]
{
    return (const uint8_t (*)[3])w->pal;
}

enum { INFRARED_FADE = 181 };

static void update_palette(world *w)
{
    const uint8_t (*base)[3] = w->no_textures ? w->flat_pal : w->normal_pal;
    const int blend = w->ir_blend;
    for (int i = 0; i < 256; i++)
        for (int k = 0; k < 3; k++)
            w->pal[i][k] = (uint8_t)((base[i][k] * (INFRARED_FADE - blend) + w->ir_pal[i][k] * blend) / INFRARED_FADE);
}

void world_infrared(world *w, int on, int ticks)
{
    w->infrared = on;
    if (!w->ir_loaded || ticks <= 0) return;
    int blend = w->ir_blend + (on ? ticks : -ticks);
    if (blend < 0) blend = 0;
    if (blend > INFRARED_FADE) blend = INFRARED_FADE;
    if (blend == w->ir_blend) return;
    w->ir_blend = blend;
    update_palette(w);
}

/* 0x10052e3e uses the sine table at 0x1028e7a0. It rounds the half-angle to
 * 1/512 of a quadrant, then 0x10052fcb composes the quaternions as Z * (X * Y). */
static float scene_half_angle(float degrees)
{
    float reduced = fmodf(degrees, 360.0f);
    float steps = floorf(fabsf(reduced) * (512.0f / 180.0f) + 0.5f);
    return copysignf(steps * (PI_F / 1024.0f), reduced);
}

static void scene_quaternion(float ax, float ay, float az, float turn[4])
{
    float x = scene_half_angle(ax), y = scene_half_angle(ay), z = scene_half_angle(az);
    const float qx[4] = {sinf(x), 0, 0, cosf(x)};
    const float qy[4] = {0, sinf(y), 0, cosf(y)};
    const float qz[4] = {0, 0, sinf(z), cosf(z)};
    anim_qmul(qx, qy, turn);
    anim_qmul(qz, turn, turn);
}

/* 0x100955b7: apply this frame's increment before the old local turn. */
static void rotate_scene_object(mission_obj *obj, float ticks)
{
    float turn[4];
    scene_quaternion(ticks * obj->spin[0], ticks * obj->spin[1], ticks * obj->spin[2], turn);
    anim_qmul(turn, obj->spin_turn, obj->spin_turn);
    float *q = obj->spin_turn;
    float length = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (int i = 0; i < 4; i++) q[i] /= length;
    float matrix[9];
    anim_quat_matrix(q, matrix);
    mission_rot_mul(matrix, obj->lm, obj->m);
}

/* 0x1001239d: a path sets the node's local position to a lagged linear interpolation,
 * and the angles follow the current key. The optional facing uses that segment's direction. */
static void follow_scene_path(mission_obj *obj, const mission_path *path, float ticks, float elapsed)
{
    if (obj->hidden || obj->path_done) return;
    if (obj->path_start < 0.0f) {
        obj->path_start = ticks;
        memcpy(obj->lpos, path->key[0].pos, sizeof obj->lpos);
        memset(obj->rot, 0, sizeof obj->rot);
    }
    float time = ticks - obj->path_start;
    float duration = (float)path->duration;
    if (obj->path_mode != MISSION_PATH_LOOP) duration -= (float)path->key[path->count - 1].ticks;
    if (time > duration) {
        if (obj->path_mode == MISSION_PATH_ONCE) {
            obj->path_done = 1;
            return;
        }
        if (obj->path_mode == MISSION_PATH_REPEAT) {
            obj->path_start = ticks;
            time = 0.0f;
            memcpy(obj->lpos, path->key[0].pos, sizeof obj->lpos);
        } else {
            time = fmodf(time, duration);
            obj->path_start = ticks - time;
        }
    }

    int i = 0;
    while (i < path->count - 1 &&
           (path->key[i].ticks == 0 || time > (float)path->key[i].ticks)) {
        time -= path->key[i].ticks;
        i++;
    }
    const mission_path_key *key = &path->key[i];
    const mission_path_key *next = &path->key[(i + 1) % path->count];
    float step = key->ticks > 0 ? time / (float)key->ticks : 0.0f;
    /* The three position lags and the three 360-degree angle lags use 0.3 * 181 ticks. */
    float blend = fminf(elapsed / (0.3f * 181.0f), 1.0f);
    float facing[3] = {key->turn[0], key->turn[1], key->turn[2]};
    if (obj->path_face) {
        float delta_y = (next->pos[1] - key->pos[1]) / 65536.0f;
        facing[0] -= asinf(fmaxf(-1.0f, fminf(1.0f, delta_y))) * (180.0f / PI_F);
        facing[1] += atan2deg(next->pos[0] - key->pos[0], next->pos[2] - key->pos[2]);
    }
    for (int axis = 0; axis < 3; axis++) {
        float target = key->pos[axis] + step * (next->pos[axis] - key->pos[axis]);
        obj->lpos[axis] += blend * (target - obj->lpos[axis]);
        obj->rot[axis] += blend * remainderf(facing[axis] - obj->rot[axis], 360.0f);
    }
    float turn[4];
    scene_quaternion(obj->rot[0], obj->rot[1], obj->rot[2], turn);
    anim_quat_matrix(turn, obj->lm);
}

static void place_scene_child(mission_obj *obj, const mission_obj *parent)
{
    const float *m = parent->m, *p = obj->lpos;
    mission_rot_mul(m, obj->m, obj->m);
    obj->x = parent->x + m[0] * p[0] + m[1] * p[1] + m[2] * p[2];
    obj->y = parent->y + m[3] * p[0] + m[4] * p[1] + m[5] * p[2];
    obj->z = parent->z + m[6] * p[0] + m[7] * p[1] + m[8] * p[2];
}

static void update_scene_objects(world *w, float ticks, float elapsed)
{
    if (!w->has_animated_objects) return;
    for (int i = 0; i < w->m.nobj; i++) {
        mission_obj *o = &w->m.obj[i];
        if (o->ground || !o->animated) continue;
        if (o->path) follow_scene_path(o, &w->m.path[o->path - 1], ticks, elapsed);
        if (o->spin[0] || o->spin[1] || o->spin[2]) rotate_scene_object(o, elapsed);
        else memcpy(o->m, o->lm, sizeof o->m);
        if (o->parent >= 0) {
            place_scene_child(o, &w->m.obj[o->parent]);
        } else if (o->path && o->path_start >= 0.0f) {
            o->x = o->lpos[0]; o->y = o->lpos[1]; o->z = o->lpos[2];
        }
        int id = w->obj_inst[i];
        if (id < 0) continue;
        int last = id + w->inst[id].wreck_parts;
        for (int j = id; j <= last; j++) set_scene_pose(&w->inst[j], o);
    }
}

void world_set_time(world *w, double seconds)
{
    double ticks = seconds * 200.0;   /* the sim's tick is 5 ms (0x1001fe62, 0x1001fd80) */
    w->sky_ticks = (float)ticks;
    float whole = (float)floor(ticks + 1e-8);
    if (whole <= w->scene_ticks) return;
    update_scene_objects(w, whole, whole - w->scene_ticks);
    w->scene_ticks = whole;
}

void world_set_options(world *w, int textures, int sky, int filter)
{
    if (w->no_textures != !textures) {
        w->no_textures = !textures;
        update_palette(w);
    }
    w->no_sky = !sky;
    w->no_filter = !filter;
}

int world_set_software(world *w, int on)
{
    w->software = on && w->luma;
    return w->software;
}

void world_stats(const world *w, int *objects, int *models, int *textures, int *missing_tex)
{
    *objects = w->ninst; *models = w->nmeshes; *textures = w->ntexs; *missing_tex = w->missing;
}

void world_start_camera(const world *w, camera *cam)
{
    int f;
    /* Horizontal field of view: the eyepoint's focal length is half the view width times the zoom (+0x18, 1.0
     * unzoomed; HGSIM 0x100b8496), so the cockpit view is 90 degrees across. */
    cam->pitch = 0; cam->fov = 90; cam->roll = 0;
    mission_start st = mission_group_start(&w->m, 0);
    if (st.found) {
        /* The player's squad is group 0 (HGSHELL 0x100ff1e6 writes the player's GPS with group 0, leader 1, role 0).
         * SimMain's DoFirstObjtv puts the group's leader on its start navpoint, facing the navpoint's heading
         * (0x10066a68 -> 0x1004271a); the gear then stands on the ground. */
        float h = st.heading * 3.14159265f / 180.0f;
        cam->yaw = st.heading;
        /* The gear's origin stands 245.3 above the ground (its skeleton's foot depth, gear +0x24 -> +0x53c, set by the
         * GPS loader 0x100c4b3a from node positions), and the eye rides on the skeleton 171.3 above the origin and
         * 48.3 ahead of it. Both are read from the running original at mission 1's start (the Hunter at rest:
         * ground 73.0, gear 318.3, eyepoint 0x1011f908 at 489.6). The skeleton maths behind them is not traced yet,
         * so these are MEASURED for the Hunter, not traced. */
        cam->x = st.x + sinf(h) * 48.3f;
        cam->z = st.z + cosf(h) * 48.3f;
        cam->y = world_ground_height(w, st.x, st.z, &f) + 245.3f + 171.3f;
        if (f) return;
    }
    cam->x = (w->gmin[0] + w->gmax[0]) * 0.5f;
    cam->z = (w->gmin[2] + w->gmax[2]) * 0.5f;
    cam->y = world_ground_height(w, cam->x, cam->z, &f) + 600.0f;
    cam->yaw = 0; cam->pitch = -5; cam->fov = 75; cam->roll = 0;
}

void world_free(world *w)
{
    if (!w) return;
    for (int i = 0; i < w->nmeshes; i++) { free(w->meshes[i].v); free(w->meshes[i].p); }
    for (int i = 0; i < w->ntexs; i++) {
        free(w->texs[i].px);
        free(w->texs[i].xel);
        free(w->texs[i].flat_xel);
    }
    free(w->luma);
    free(w->draw_vertices);
    free(w->meshes); free(w->texs); free(w->inst); free(w->obj_inst); free(w->anims);
    for (int k = 0; k < WORLD_SHOT_KINDS; k++) free(w->shot_pool[k]);
    mission_free(&w->m);
    free(w);
}

/* ---- drawing ---- */

/* The near plane (camera +0x3c, set by 0x100b8496): half the view's width x 0.5 + 1, 161 for the 640-wide view,
 * whatever the window's size; 8 in the track view (0x1003719d's caller, view mode 1) and for the player's own arm in
 * the cockpit (0x10090d53). Polygons are clipped there (0x10092667: z >= +0x3c). */
#define NEAR_640 161.0f
static float g_near = NEAR_640;
#define NEAR_Z g_near

static int clip_near(const vview *in, int n, vview *out)
{
    int m = 0;
    for (int i = 0; i < n; i++) {
        const vview *a = &in[i], *b = &in[(i + 1) % n];
        int ain = a->z >= NEAR_Z, bin = b->z >= NEAR_Z;
        if (ain) out[m++] = *a;
        if (ain != bin) {
            float t = (NEAR_Z - a->z) / (b->z - a->z);
            vview v = { a->x + t * (b->x - a->x), a->y + t * (b->y - a->y), NEAR_Z,
                        a->u + t * (b->u - a->u), a->v + t * (b->v - a->v), a->lr + t * (b->lr - a->lr),
                        a->lg + t * (b->lg - a->lg), a->lb + t * (b->lb - a->lb), a->f + t * (b->f - a->f),
                        a->lum + t * (b->lum - a->lum), a->flash + t * (b->flash - a->flash), -1 };
            out[m++] = v;
        }
    }
    return m;
}

static void normal_in_world(const instance *in, const wtb_vertex *v, float n[3])
{
    if (in->has_m) {
        n[0] = in->m[0] * v->nx + in->m[1] * v->ny + in->m[2] * v->nz;
        n[1] = in->m[3] * v->nx + in->m[4] * v->ny + in->m[5] * v->nz;
        n[2] = in->m[6] * v->nx + in->m[7] * v->ny + in->m[8] * v->nz;
    } else {
        n[0] = v->nx * in->rc + v->nz * in->rs;
        n[1] = v->ny;
        n[2] = -v->nx * in->rs + v->nz * in->rc;
    }
}

/* The 3D renderers' vertex light (HGSIM 0x1004bad6; the intensity is 0x1009250c: i = clamp(dot(normal, light) /
 * |light| * 128, -127, 127), the 128 at 0x101035e8):
 *   start from hambient;
 *   the ART record's LITE light (on unless its direction is 999999 x3) adds gl * j >> 7, j = i * hardwareintensity / 128;
 *   SKYGND's l1 and l2 add colour * j >> 7, j = i * 255 / 128;
 * each only when j > 0, then each channel is clamped to 0..255. The normal is the vertex's (stored negated, as loaded). */
static void light_vertex(const world *w, const instance *in, const wtb_vertex *v, vview *o)
{
    const skygnd *s = &w->sky;
    const mission *m = &w->m;
    if (!s->found) { o->lr = o->lg = o->lb = 1.0f; return; }
    float n[3];
    normal_in_world(in, v, n);
    int c[3] = {s->hambient[0], s->hambient[1], s->hambient[2]};
    if (m->has_lite && !(m->lite_dir[0] == 999999 && m->lite_dir[1] == 999999 && m->lite_dir[2] == 999999)) {
        float lx = (float)m->lite_dir[0], ly = (float)m->lite_dir[1], lz = (float)m->lite_dir[2];
        float len = sqrtf(lx * lx + ly * ly + lz * lz);
        int hi = s->hardwareintensity < 0 ? 0 : s->hardwareintensity > 0x80 ? 0x80 : s->hardwareintensity;   /* 0x1004b249 */
        if (len > 0) {
            int i = (int)((n[0] * lx + n[1] * ly + n[2] * lz) / len * 128.0f);
            if (i > 127) i = 127;
            if (i < -127) i = -127;
            int j = (int)((float)(i * hi) / 128.0f);
            if (j > 0) for (int k = 0; k < 3; k++) c[k] += s->gl[k] * j >> 7;
        }
    }
    const float *dirs[2] = {s->l1dir, s->l2dir};
    const int *cols[2] = {s->l1, s->l2};
    for (int l = 0; l < 2; l++) {
        float d = n[0] * dirs[l][0] + n[1] * dirs[l][1] + n[2] * dirs[l][2];
        int i = (int)(d * 128.0f);
        if (i > 127) i = 127;
        if (i < -127) i = -127;
        int j = (int)((float)(i * 255) / 128.0f);
        if (j > 0) for (int k = 0; k < 3; k++) c[k] += cols[l][k] * j >> 7;
    }
    for (int k = 0; k < 3; k++) c[k] = c[k] < 0 ? 0 : c[k] > 255 ? 255 : c[k];
    o->lr = (float)c[0] / 255.0f; o->lg = (float)c[1] / 255.0f; o->lb = (float)c[2] / 255.0f;
}

/* 0x1009250c with 0x107c276c clear: d = p - pos; all |d| below 1e-7 (0x101035e0) gives 0x7f, else
 * ftol(dot(n, d) / |d| x 128) (the dot and the quotient held in floats), -127..127 */
static int point_i(const float p[3], float x, float y, float z, const wtb_vertex *v)
{
    float dx = p[0] - x, dy = p[1] - y, dz = p[2] - z;
    if (fabsf(dx) < 1e-7f && fabsf(dy) < 1e-7f && fabsf(dz) < 1e-7f) return 0x7f;
    float dot = v->nx * dx + v->ny * dy + v->nz * dz;
    float q = dot / sqrtf(dx * dx + dy * dy + dz * dz);
    int i = (int)(q * 128.0f);
    if (i < -0x7f) i = -0x7f;
    if (i > 0x7f) i = 0x7f;
    return i;
}

/* A polygon's point lights (0x1004bad6's last pass, 0x1004b7f3): for each light in the list whose box (its world
 * position +- radius) holds one of the polygon's vertices' world positions (+0xc..+0x14), 0x107c2f84.. = the light's
 * model-space position (0x1004b44a: M^T (light - the object's position)) minus the polygon's first vertex's model
 * position (+0..+8); "near" when that is under 1e-7 on every axis (0x1010113c). Each vertex then takes 0x80 when near,
 * else 0x1009250c(its world position, its model normal +0x30) - the spaces mixed as the original mixes them. */
typedef struct { int n; float d0[WORLD_LIGHTS][3]; int near_[WORLD_LIGHTS]; } poly_lights;

/* The Direct3D look's vertex shade (DX5DRAW). 0x1006fffd sets 0x1014b954 only for a "3DFX" or "POWERVR" plugin, so
 * with DX5DRAW the sim hands each vertex the view's tint (0x10118198: white) as its colour (0x100012c5), not the
 * coloured light sums above, and DX5DRAW's colour is alpha | tint byte x I >> 8 per channel (0x10004360), I the
 * vertex intensity: 0x1004bad6's 3D branch - hardwareambient in the eyepoint (+0x2a, 0x1008d233 / 0x1004b43d)
 * plus the LITE light's i x
 * hardwareintensity / 128 (0x1004b249) when that is > 0, doubled (DAT_1014a5e8), held to 0x80, times the draw word's
 * scale (255 for textured kinds) >> 10, 4..31 (0x10026610). The caller converts the row to the texel's multiplier
 * (0x100012c5) or to a palette shade. The vertex's +0x2b carries the fog. */
static int d3d_intensity(const world *w, const instance *in, const wtb_vertex *v, const poly_lights *pl, const float *wp)
{
    const skygnd *s = &w->sky;
    const mission *m = &w->m;
    int L = m->has_lite ? m->lite_ambient : 0;
    if (s->found) L = w->no_textures ? s->gambient : s->hardwareambient;
    /* Bring the mission's palette-lighting ambient into the doubled 3D scale as a vehicle fill light. */
    if (!w->no_textures && in->vehicle && m->has_lite && m->lite_ambient / 2 > L) L = m->lite_ambient / 2;
    if (m->has_lite && !(m->lite_dir[0] == 999999 && m->lite_dir[1] == 999999 && m->lite_dir[2] == 999999)) {
        float lx = (float)m->lite_dir[0], ly = (float)m->lite_dir[1], lz = (float)m->lite_dir[2];
        float len = sqrtf(lx * lx + ly * ly + lz * lz);
        int hi = s->found ? (w->no_textures ? s->gintensity : s->hardwareintensity) : 0x80;
        if (hi < 0) hi = 0;
        if (hi > 0x80) hi = 0x80;
        if (len > 0) {
            float n[3];
            normal_in_world(in, v, n);
            int i = (int)((n[0] * lx + n[1] * ly + n[2] * lz) / len * 128.0f);
            if (i > 127) i = 127;
            if (i < -127) i = -127;
            int li = (int)((float)(i * hi) / 128.0f);
            if (li > 0) L += li;
        }
    }
    if (L < 0) L = 0;
    for (int k = 0; pl && k < pl->n; k++) {   /* the point lights (0x1004bad6), each while under 0x80 */
        if (L >= 0x80) break;
        int i = pl->near_[k] ? 0x80 : point_i(pl->d0[k], wp[0], wp[1], wp[2], v);
        if (i > 0) L += i;
    }
    return L >= 0x40 ? 0x80 : L * 2;
}

static int light_row(int intensity, unsigned scale, int minimum)
{
    int row = (int)(intensity * scale >> 10);
    if (row < minimum) row = minimum;
    if (row > 31) row = 31;
    return row;
}

/* 0x100306f3: Direct3D uses the view's tint as the polygon's vertex colour.
 * Fog uses the mission colour independently of that modulation. */
static const float infrared_tint = 75.0f / 255.0f;

static uint32_t infrared_color(uint32_t color)
{
    uint32_t r = (color >> 16 & 255u) * 75u / 255u;
    uint32_t b = (color & 255u) * 75u / 255u;
    return (color & 0xff00ff00u) | r << 16 | b;
}

/* Project one part of the cloud plane with its per-vertex visibility. */
static void draw_cloud_strip(raster_target *t, const camera *cam, float f,
                             const float (*rel)[3], const float (*uv)[2], const float visibility[2],
                             float tint, const raster_texture *tx)
{
    float cy = cosf(cam->yaw * PI_F / 180), sy = sinf(cam->yaw * PI_F / 180);
    float cp = cosf(cam->pitch * PI_F / 180), sp = sinf(cam->pitch * PI_F / 180);
    vview pin[4], pout[8];
    for (int k = 0; k < 4; k++) {
        float px = rel[k][0], py = rel[k][1], pz = rel[k][2];
        float x1 = px * cy - pz * sy, z1 = px * sy + pz * cy;
        vview v = {.x = x1, .y = py * cp - z1 * sp, .z = py * sp + z1 * cp,
                   .u = uv[k][0], .v = uv[k][1], .f = visibility[k / 2]};
        world_view_roll(cam, &v.x, &v.y);
        pin[k] = v;
    }
    int m = clip_near(pin, 4, pout);
    raster_vertex rv[8];
    for (int k = 0; k < m; k++) {
        float iz = 1.0f / pout[k].z;
        rv[k].x = (float)t->w * 0.5f + pout[k].x * f * iz;
        rv[k].y = (float)t->h * 0.5f - pout[k].y * f * iz;
        rv[k].iw = iz; rv[k].u = pout[k].u; rv[k].v = pout[k].v;
        rv[k].r = rv[k].b = tint; rv[k].g = 1.0f; rv[k].fog = pout[k].f; rv[k].lum = 0.0f;
    }
    for (int k = 1; k + 1 < m; k++) raster_triangle(t, &rv[0], &rv[k], &rv[k + 1], tx, 0xff000000u);
}

/* The horizon (HGSIM 0x1008dff3), screen space, for both looks:
 *   - the colour above the horizon line (skycolor[0] in software, [4] in 3D) and below it ([2] / [5]), palette
 *     indices into the mission palette (the PALG slot for the time of day, mission.c);
 *   - a band of the horizon texture (horizontexture in software, hardwarehorizon in 3D: the SKYGND parser copies one
 *     or the other into the same slot) standing on the horizon line. Its height is DAT_1011fa58: 36, scaled to the
 *     screen by the view transform (0x100763fb / 0x1007602d) - 128 at 640 x 480 in the running original. U runs from
 *     1 - heading / 360 * 8 (0 when above 4) across `horizontile` units over the centred 4:3 area, V 0.01 .. 0.99.
 *     In software its vertices carry intensity 0x80 (table row 16, the identity row).
 * Then, 3D only, the cloud layer (0x1008da61): a quad in world space around the eye, 80000 wide, its near edge
 * 500 / tan(45 - pitch) ahead and 500 above the eye, its far edge 40000 ahead and 100 below the eye. The skytexture
 * repeats every 40000 / skycolor[3] units (texel coordinates are taken relative to the eye, so the layer moves with
 * the viewer) and drifts along u and v by skyspeed / 46336 per 5 ms tick (0x1001fe62), wrapping at 256. */
static uint32_t horizon_sample(const world *w, const raster_texture *tx, float u, int row, uint32_t sky)
{
    int col = (int)floorf(u * (float)tx->w) % tx->w;
    if (col < 0) col += tx->w;
    size_t index = (size_t)row * tx->w + col;
    if (tx->idx) {
        uint8_t ix = tx->idx[index];
        if (ix == 0xff) return sky;
        const uint8_t *p = w->pal[w->luma ? w->luma[16 * 256 + ix] : ix];
        return 0xff000000u | ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
    }
    uint32_t color = tx->texels[index];
    if (!(color >> 24)) return sky;
    return w->infrared ? infrared_color(color) : color;
}

static void draw_clouds(const world *w, raster_target *t, const camera *cam, float f, float cos_roll, float sin_roll)
{
    if (w->software || w->no_sky || w->sky_tex < 0 || !w->texs[w->sky_tex].px || !w->sky.found) return;
    const skygnd *s = &w->sky;
    const raster_texture *texture = &w->texs[w->sky_tex].rt;
    const float far = 40000.0f, far_height = -100.0f;
    float pitch = cam->pitch * PI_F / 180.0f;
    float near = 500.0f / tanf((45.0f + cam->pitch) * PI_F / 180.0f);
    float near_height = 500.0f;
    if (!isfinite(near) || near >= far - 1.0f) return;

    /* The retail cloud polygon starts above the viewport and ends just below its horizon. */
    float cx = (float)t->w * 0.5f, cy = (float)t->h * 0.5f;
    float top_ray = (fabsf(sin_roll) * cx + fabsf(cos_roll) * cy) / f;
    float side_ray = (fabsf(cos_roll) * cx + fabsf(sin_roll) * cy) / f;
    float cp = cosf(pitch), sp = sinf(pitch);
    float slope = (far_height - near_height) / (far - near);
    float ray_y = sp + cp * top_ray, ray_z = cp - sp * top_ray;
    float rise = ray_y - slope * ray_z;
    float visible_near = near;
    float near_visibility = 1.0f;
    if (rise > 0.0f) {
        float reach = (near_height - slope * near) * ray_z / rise;
        if (reach < near) {
            near_height += slope * (reach - near);
            near = reach;
        } else if (reach < far) {
            float z_near = near * cp + near_height * sp;
            float z_far = far * cp + far_height * sp;
            if (z_near > 0.0f && z_far > 0.0f) {
                float near_ray = (near_height * cp - near * sp) / z_near;
                float far_ray = (far_height * cp - far * sp) / z_far;
                if (near_ray > top_ray && top_ray > far_ray) {
                    /* 0x1008d663 sets fog to clear at the near edge and opaque at the far edge.
                     * DX5DRAW clips the already projected polygon and interpolates its fog byte at the clip edge. */
                    near_visibility = (top_ray - far_ray) / (near_ray - far_ray);
                    visible_near = reach;
                }
            }
        }
    }
    float side = fmaxf(far, side_ray * fmaxf(near * cp + near_height * sp, far * cp + far_height * sp));

    float yaw = cam->yaw * PI_F / 180.0f, sh = sinf(yaw), ch = cosf(yaw);
    int rate = s->skycolor[3] > 0x100 ? 0x100 : s->skycolor[3];
    float period = far / (float)(rate > 0 ? rate : 1);
    float scroll = fmodf(w->sky_ticks * s->skyspeed / 46336.0f, 256.0f);
    float tint = w->infrared ? infrared_tint : 1.0f;
    /* Subdivide in world space to keep the fog interpolation close to the original perspective curve in both
     * rasterizers. The subdivisions grow toward the horizon, where many world units occupy only a few pixels. */
    int strips = s->fogswitch ? 24 : 1;
    float start = near, start_fog = near_visibility;
    if (!s->fogswitch) start_fog = 1.0f;
    /* The CPU horizon fills color directly, leaving depth from the previous view. */
    if (!t->ops) raster_clear_depth(t);
    for (int i = 1; i <= strips; i++) {
        float u = (float)i / (float)strips;
        float end = near + (far - near) * u * u;
        float start_height = near_height + slope * (start - near);
        float end_height = near_height + slope * (end - near);
        float rel[4][3] = {
            {start * sh - side * ch, start_height, start * ch + side * sh},
            {start * sh + side * ch, start_height, start * ch - side * sh},
            {end * sh + side * ch, end_height, end * ch - side * sh},
            {end * sh - side * ch, end_height, end * ch + side * sh},
        };
        float uv[4][2];
        for (int k = 0; k < 4; k++) {
            uv[k][0] = rel[k][0] / period + scroll;
            uv[k][1] = rel[k][2] / period + scroll;
        }
        float end_fog = s->fogswitch ? near_visibility * fminf(1.0f, (far - end) / (far - visible_near)) : 1.0f;
        float visibility[2] = {start_fog, end_fog};
        draw_cloud_strip(t, cam, f, (const float (*)[3])rel, (const float (*)[2])uv, visibility, tint, texture);
        start = end;
        start_fog = end_fog;
    }
}

static void gpu_sky_band(raster_target *t, float top, float bottom, float extent, float cs, float sn,
                         float left, float base_w, float u0, float tile, const raster_texture *tex, uint32_t color, float tint)
{
    if (top >= bottom) return;
    float cx = t->w * 0.5f, cy = t->h * 0.5f;
    raster_vertex v[4];
    for (int i = 0; i < 4; i++) {
        float x = (i == 0 || i == 3) ? -extent : extent;
        float y = (i < 2 ? top : bottom) - cy;
        v[i] = (raster_vertex){.x = cx + cs * x - sn * y, .y = cy + sn * x + cs * y,
                               .u = u0 + tile * (x + cx - left) / base_w, .v = i < 2 ? 0.01f : 0.99f,
                               .r = tint, .g = 1, .b = tint, .fog = 1, .lum = 15};
    }
    unsigned flags = RASTER_NO_DEPTH | RASTER_NEAREST;
    t->ops->triangle(t, &v[0], &v[1], &v[2], tex, color, flags);
    t->ops->triangle(t, &v[0], &v[2], &v[3], tex, color, flags);
}

static void draw_horizon(const world *w, raster_target *t, const camera *cam, float f)
{
    const skygnd *s = &w->sky;
    uint32_t above = 0xff8fb4d8u, below = 0xff8fb4d8u;
    int sw = w->software;
    if (s->found) {
        int top = w->no_textures ? 192 : s->skycolor[sw ? 0 : 4] & 255;
        int bottom = w->no_textures ? 223 : s->skycolor[sw ? 2 : 5] & 255;
        const uint8_t *a = w->pal[top], *b = w->pal[bottom];
        above = 0xff000000u | ((uint32_t)a[0] << 16) | ((uint32_t)a[1] << 8) | a[2];
        below = 0xff000000u | ((uint32_t)b[0] << 16) | ((uint32_t)b[1] << 8) | b[2];
    }
    int infrared = !sw && w->infrared;
    if (infrared) {
        above = infrared_color(above);
        below = infrared_color(below);
    }
    float hy = (float)t->h * 0.5f - tanf(cam->pitch * PI_F / 180) * f;   /* the horizon's screen row */
    float band = 128.0f * (float)t->h / 480.0f;
    int ht = w->no_textures ? -1 : sw ? w->sw_horizon_tex : w->horizon_tex;
    const raster_texture *tx = ht < 0 ? NULL : sw ? (w->texs[ht].xel ? &w->texs[ht].srt : NULL)
                                              : (w->texs[ht].px ? &w->texs[ht].rt : NULL);
    float heading = fmodf(cam->yaw, 360.0f);
    if (heading < 0) heading += 360.0f;
    float u0 = 1.0f - heading / 360.0f * 8.0f;
    if (u0 > 4.0f) u0 = 0.0f;
    float tile = s->horizontile > 0 ? s->horizontile : 1.0f;
    float base_w = (float)t->h * (4.0f / 3.0f);
    float left = ((float)t->w - base_w) * 0.5f;
    float roll = cam->roll * PI_F / 180;
    float cs = cosf(roll), sn = sinf(roll);
    float cx = (float)t->w * 0.5f, cy = (float)t->h * 0.5f;
    if (t->ops) {
        float extent = (float)(t->w + t->h);
        gpu_sky_band(t, cy - extent, fminf(hy, cy + extent), extent, cs, sn, left, base_w, u0, tile, NULL, above, 1.0f);
        gpu_sky_band(t, fmaxf(hy, cy - extent), cy + extent, extent, cs, sn, left, base_w, u0, tile, NULL, below, 1.0f);
        if (tx && isfinite(hy) && hy > cy - extent && hy - band < cy + extent)
            gpu_sky_band(t, hy - band, hy, extent, cs, sn, left, base_w, u0, tile, tx, above, infrared ? infrared_tint : 1.0f);
        draw_clouds(w, t, cam, f, cs, sn);
        raster_clear_depth(t);
        return;
    }
    for (int y = 0; y < t->h; y++) {
        uint32_t *row = t->color + (size_t)y * t->w;
        float fy = (float)y + 0.5f;
        if (cam->roll != 0.0f) {
            /* Undo the screen rotation before sampling the rectangular horizon band. */
            float ux = cs * (0.5f - cx) + sn * (fy - cy) + cx;
            float uy = -sn * (0.5f - cx) + cs * (fy - cy) + cy;
            for (int x = 0; x < t->w; x++) {
                float py = uy - sn * (float)x;
                uint32_t color = py < hy ? above : below;
                if (tx && py >= hy - band && py < hy) {
                    float u = u0 + tile * (ux + cs * (float)x - left) / base_w;
                    float v = 0.01f + 0.98f * (py - (hy - band)) / band;
                    color = horizon_sample(w, tx, u, (int)(v * (float)tx->h), above);
                }
                row[x] = color;
            }
        } else if (tx && fy >= hy - band && fy < hy) {
            float v = 0.01f + 0.98f * (fy - (hy - band)) / band;
            int ty = (int)(v * (float)tx->h);
            for (int x = 0; x < t->w; x++) {
                float u = u0 + tile * ((float)x + 0.5f - left) / base_w;
                row[x] = horizon_sample(w, tx, u, ty, above);
            }
        } else {
            uint32_t c = fy < hy ? above : below;
            for (int x = 0; x < t->w; x++) row[x] = c;
        }
    }
    draw_clouds(w, t, cam, f, cs, sn);
    raster_clear_depth(t);
}

/* SOFTWARE look: a textured vertex's luma row (HGSIM 0x1004bad6, the I76DRAW path; DAT_1014a5e8 == 0).
 *   L = the ART record's LITE ambient (+0x14)
 *   + the LITE light: i = clamp(dot(normal, dir) / |dir| * 128, -127, 127) (0x1009250c), L += i * globalintensity / 128
 *     when that is > 0. A LITE direction of 999999 x3 turns it off (0x100c1152).
 *   + fog, when fogswitch is on (the software path clamps a negative fogswitch to 0, 0x1008ceab):
 *     L += 128 - visibility * 128 (0x1004b93a: 1 up to density Z, 0 at the far distance, the VIEW chunk's * 2.5)
 *   - or, when the LITE shadedist is set (it replaces fog): beyond it, L -= 128 - shadedist / z * globalintensity
 *   then L is clamped to 0..128 and the polygon's draw word scales it: row = L * 255 >> 10 for textured kinds
 *   (0x10026610: 0x2000 / 0x5000-0x7000 / 0xb000-0xe000), clamped to 4..31. z is the vertex's view depth (+8).
 * The sim hands the plugin row << 3 as the vertex intensity. I76DRAW scales it by 1/255, and its rasterizers index
 * their table with (1 - that) * 7936 (31 * 256, 8.8 fixed point), interpolated across the polygon; the sim hands the
 * table over upside down (0x1000103f), so table row 31 - index is the TBL row. Returns that index (the rasterizer flips
 * it). */
/* the fog's visibility at view depth z of a vertex at world height y (0x1004b93a / 0x10091d9b): 1 up to density Z (near), 0 at
 * the far distance; then the height term, density X (H) and Y (m): at y <= 0 times m when H < 0, else by
 * f = H > 0 ? H / y : -y / H, times m below m, times f below 1 */
static float fog_vis(const world *w, float z, float y, float ffar)
{
    const skygnd *s = &w->sky;
    float H = s->density[0], mn = s->density[1], fnear = s->density[2];
    float c;
    if (fnear == 0.0f) c = 1.0f;
    else {
        if (z < fnear || ffar <= fnear) c = 1.0f;
        else if (ffar <= z) c = 0.0f;
        else c = 1.0f - (z - fnear) / (ffar - fnear);
        if (c > 1.0f) c = 1.0f;
        if (c < 0.0f) c = 0.0f;
    }
    if (H != 0.0f) {
        if (y <= 0.0f) { if (H < 0.0f) c *= mn; }
        else {
            float f = H > 0.0f ? H / y : -y / H;
            if (f < mn) c *= mn;
            else if (f < 1.0f) c *= f;
        }
    }
    return c;
}

/* the fog's eye factor (0x100b8120, per frame: 0x10118188): 1, or by the eye's height as the height term (there
 * f = H > 0 ? H / eye_y : -H * eye_y), times 128 in the software look (255 in 3D) */
static float fog_eye(const world *w, float eye_y, float scale)
{
    const skygnd *s = &w->sky;
    float H = s->density[0], mn = s->density[1], e = 1.0f;
    if (H != 0.0f) {
        if (eye_y <= 0.0f) { if (H < 0.0f) e = mn; }
        else {
            float f = H > 0.0f ? H / eye_y : -H * eye_y;
            if (f < mn) e = mn;
            else if (f < 1.0f) e = f;
        }
    }
    return e * scale;
}

static int software_L(const world *w, const instance *in, const wtb_vertex *v, float z, float eye_y,
                      float far, const poly_lights *pl, const float *wp)
{
    const mission *m = &w->m;
    const skygnd *s = &w->sky;
    int gi = s->found ? (w->no_textures ? s->gintensity : s->globalintensity) : 0x80;
    if (gi < 0) gi = 0;
    if (gi > 0x80) gi = 0x80;   /* 0x1004b249 */
    int L = m->has_lite ? m->lite_ambient : 0;
    if (s->found && w->no_textures) L = s->gambient;
    if (m->has_lite && !(m->lite_dir[0] == 999999 && m->lite_dir[1] == 999999 && m->lite_dir[2] == 999999)) {
        float lx = (float)m->lite_dir[0], ly = (float)m->lite_dir[1], lz = (float)m->lite_dir[2];
        float len = sqrtf(lx * lx + ly * ly + lz * lz);
        if (len > 0) {
            float n[3];
            normal_in_world(in, v, n);
            int i = (int)((n[0] * lx + n[1] * ly + n[2] * lz) / len * 128.0f);
            if (i > 127) i = 127;
            if (i < -127) i = -127;
            int li = (int)((float)(i * gi) / 128.0f);
            if (li > 0) L += li;
        }
    }
    int shadedist = m->has_lite ? m->lite_shadedist : 0;
    if (shadedist < 1) {
        int fs = s->found && far > 0.0f ? s->fogswitch : 0;
        if (fs > 0) {
            /* vertex +0x2b = (byte)ftol(vis(z, world y) x the eye factor); L += 0x80 - it (0x1004bad6) */
            int b = (int)(fog_vis(w, z, wp[1], far) * fog_eye(w, eye_y, 128.0f)) & 0xff;
            L += 0x80 - b;
            if (L < 0) L = 0;
        }
    } else if ((float)shadedist < z) {
        L -= 0x80 - (int)((float)shadedist / z * (float)gi);
        if (L < 0) L = 0;
    }
    /* the point lights, each while the vertex is under 0x80 */
    for (int k = 0; pl && k < pl->n; k++) {
        if (L >= 0x80) break;
        int i = pl->near_[k] ? 0x80 : point_i(pl->d0[k], wp[0], wp[1], wp[2], v);
        if (i > 0) L += i;
    }
    return L > 0x80 ? 0x80 : L < 0 ? 0 : L;
}

static float software_luma(int row)
{
    /* I76DRAW receives row << 3 (0x100012c5) and indexes the reversed 32-row table. */
    float f = (float)(row << 3) / 255.0f;
    return (1.0f - f) * 31.0f;
}

static int damage_light(const world *w, const instance *in, int row)
{
    int level = in->damage_light;
    if (!level) return row;
    return w->m.damage_light ? row + level * (15 - row) / 15 : 0;
}

static float map_scale(int height, float range)
{
    return (float)height * (4.0f / 3.0f) / range;
}

static void outline_edge(raster_target *t, const float a[2], const float b[2], uint32_t colour)
{
    const int bound[2] = {t->w - 1, t->h - 1};
    float lo = 0, hi = 1, d[2];
    for (int k = 0; k < 2; k++) {
        d[k] = b[k] - a[k];
        if (!isfinite(a[k]) || !isfinite(d[k])) return;
        if (d[k] == 0) {
            if (a[k] < 0 || a[k] > bound[k]) return;
            continue;
        }
        float u = -a[k] / d[k], v = ((float)bound[k] - a[k]) / d[k];
        lo = fmaxf(lo, fminf(u, v));
        hi = fminf(hi, fmaxf(u, v));
    }
    if (lo > hi) return;
    int x = (int)fminf(fmaxf(0, a[0] + lo * d[0]), (float)bound[0]);
    int y = (int)fminf(fmaxf(0, a[1] + lo * d[1]), (float)bound[1]);
    int x1 = (int)fminf(fmaxf(0, a[0] + hi * d[0]), (float)bound[0]);
    int y1 = (int)fminf(fmaxf(0, a[1] + hi * d[1]), (float)bound[1]);
    if (t->ops) {
        const raster_vertex start = {.x = x + 0.5f, .y = y + 0.5f};
        const raster_vertex end = {.x = x1 + 0.5f, .y = y1 + 0.5f};
        raster_gpu_line(t, &start, &end, (float)t->sample_scale, colour, RASTER_NO_DEPTH);
        return;
    }
    int dx = abs(x1 - x), dy = -abs(y1 - y), sx = x < x1 ? 1 : -1, sy = y < y1 ? 1 : -1;
    int error = dx + dy;
    for (;;) {
        t->color[(size_t)y * t->w + x] = colour;
        if (t->sample_scale > 1) {
            if (dx >= -dy && y < bound[1]) t->color[(size_t)(y + 1) * t->w + x] = colour;
            else if (dx < -dy && x < bound[0]) t->color[(size_t)y * t->w + x + 1] = colour;
        }
        if (x == x1 && y == y1) break;
        int e2 = 2 * error;
        if (e2 >= dy) { error += dy; x += sx; }
        if (e2 <= dx) { error += dx; y += sy; }
    }
}

/* The satellite callback (0x10089672 -> 0x1008bd80) closes each outline in its object's palette colour. */
static void map_mesh(const world *w, raster_target *t, const instance *in, const mesh *ms, float dx, float dz, float scale)
{
    const uint8_t *rgb = w->pal[in->map_colour];
    uint32_t colour = 0xff000000u | (uint32_t)(rgb[0] & 0xfc) << 16 | (uint32_t)(rgb[1] & 0xfc) << 8 | (rgb[2] & 0xfc);
    for (int j = 0; j < ms->npolys; j++) {
        const mesh_poly *poly = &ms->p[j];
        if (poly->n < 2 || poly->seq) continue;
        float point[WTB_MAX_POLY][2];
        for (int k = 0; k < poly->n; k++) {
            const wtb_vertex *v = &ms->v[poly->idx[k]];
            float x = in->has_m ? in->m[0] * v->x + in->m[1] * v->y + in->m[2] * v->z : v->x * in->rc + v->z * in->rs;
            float z = in->has_m ? in->m[6] * v->x + in->m[7] * v->y + in->m[8] * v->z : v->z * in->rc - v->x * in->rs;
            point[k][0] = (float)t->w * 0.5f + (dx + x) * scale;
            point[k][1] = (float)t->h * 0.5f - (dz + z) * scale;
        }
        for (int k = 1; k < poly->n; k++) outline_edge(t, point[k - 1], point[k], colour);
        outline_edge(t, point[poly->n - 1], point[0], colour);
    }
}

static void low_light_mesh(raster_target *t, const mesh *ms, const vview *verts, float focal, float far, uint32_t colour)
{
    for (int j = 0; j < ms->npolys; j++) {
        const mesh_poly *poly = &ms->p[j];
        if (poly->n < 3 || poly->seq) continue;
        vview p[WTB_MAX_POLY], clipped[WTB_MAX_POLY * 2];
        for (int k = 0; k < poly->n; k++) {
            const vview *v = &verts[poly->idx[k]];
            p[k] = (vview){.x = v->x, .y = v->y, .z = v->z};
        }
        int count = clip_near(p, poly->n, clipped);
        if (count < 3) continue;
        /* Keep the palette colours and reveal the shape of surfaces through tone and depth. */
        const vview *a = &clipped[0], *b = &clipped[1], *c = &clipped[2];
        const float ux = b->x - a->x, uy = b->y - a->y, uz = b->z - a->z;
        const float vx = c->x - a->x, vy = c->y - a->y, vz = c->z - a->z;
        const float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
        const float length = sqrtf(nx * nx + ny * ny + nz * nz);
        const float facing = length > 0 ? fabsf(nz) / length : 0;
        raster_vertex point[WTB_MAX_POLY * 2];
        for (int k = 0; k < count; k++) {
            float iw = 1.0f / clipped[k].z;
            float fade = 1.0f - 0.65f * fminf(1.0f, clipped[k].z / far);
            float light = (0.55f + 0.45f * facing) * fade;
            point[k] = (raster_vertex){.x = (float)t->w * 0.5f + clipped[k].x * focal * iw,
                                       .y = (float)t->h * 0.5f - clipped[k].y * focal * iw,
                                       .iw = iw, .r = light, .g = light, .b = light, .fog = 1.0f};
        }
        for (int k = 1; k + 1 < count; k++) raster_triangle(t, &point[0], &point[k], &point[k + 1], NULL, colour);
    }
}

/* Muzzle flashes have a short, local falloff even on fogged SOFTWARE terrain.
 * Use the strongest contribution so a burst cannot wash out the scene. */
static float flash_at(const world *w, float x, float y, float z)
{
    /* Mission 1 terrain samples are roughly 7900 units apart. Reach the
     * neighbouring vertices even when a shot originates between samples. */
    const float radius = 12000.0f;
    float best = 0;
    for (int i = 0; i < w->nflash; i++) {
        float dx = x - w->flashes[i].x, dy = y - w->flashes[i].y, dz = z - w->flashes[i].z;
        float attenuation = 1 - (dx * dx + dy * dy + dz * dz) / (radius * radius);
        if (attenuation > 0) {
            float strength = attenuation * attenuation * w->flashes[i].ticks / w->flashes[i].life;
            if (strength > best) best = strength;
        }
    }
    return best;
}

/* A warm alpha ramp also lights texels already at the brightest palette row.
 * The half-texel inset prevents wraparound on filtered and nearest samplers. */
static void draw_flash(raster_target *t, raster_vertex *v, const vview *p, int n)
{
    static const uint32_t ramp[] = {
        0x00ffce80, 0x08ffce80, 0x10ffce80, 0x18ffce80, 0x20ffce80, 0x28ffce80, 0x30ffce80, 0x38ffce80,
        0x40ffce80, 0x48ffce80, 0x50ffce80, 0x58ffce80, 0x60ffce80, 0x68ffce80, 0x70ffce80, 0x78ffce80
    };
    static const raster_texture tex = {.w = 16, .h = 1, .texels = ramp};
    int lit = 0;
    for (int i = 0; i < n; i++) {
        float amount = p[i].flash * v[i].fog;
        if (amount > 0.03f) lit = 1;
        v[i].u = (0.5f + 15 * amount) / 16;
        v[i].v = 0.5f;
        v[i].r = v[i].g = v[i].b = v[i].fog = 1;
        v[i].iw *= 1.0001f; /* same surface, just above the depth test */
    }
    if (lit) for (int i = 1; i + 1 < n; i++)
        raster_overlay_triangle(t, v, v + i, v + i + 1, &tex);
}

static void draw_scene(world *w, raster_target *t, const camera *cam, float map_range, int low_light)
{
    int map = map_range > 0.0f;
    float scale = map ? map_scale(t->h, map_range) : 0.0f;
    float map_half_width = map ? (float)t->w * 0.5f / scale : 0.0f;
    float map_half_height = map ? (float)t->h * 0.5f / scale : 0.0f;
    float cy = cosf(cam->yaw * PI_F / 180), sy = sinf(cam->yaw * PI_F / 180);
    float cp = cosf(cam->pitch * PI_F / 180), sp = sinf(cam->pitch * PI_F / 180);
    float f = world_focal(cam, t->h);
    float roll = cam->roll * PI_F / 180, cr = cosf(roll), sr = sinf(roll);
    float side_x = (t->w * 0.5f + t->sample_scale) / f;
    float side_y = (t->h * 0.5f + t->sample_scale) / f;
    float side_x_length = sqrtf(1.0f + side_x * side_x);
    float side_y_length = sqrtf(1.0f + side_y * side_y);
    /* the far distance: the VIEW chunk's distance * 2.5 (0x100c1152 -> eyepoint +0x40, e.g. 125000 in mission 1) */
    float far2 = map ? map_range - fminf((float)w->m.map_bottom, 0.0f) : world_far(w);
    t->pal = w->software ? (const uint8_t (*)[3])w->pal : NULL;
    t->luma = w->software ? w->luma : NULL;
    t->bilinear = !w->software && !w->no_filter;   /* hgsnd +0x3c: the render state's 0x200 (0x1006fae1) */
    t->orthographic = 0;
    int sw_look = w->software;
    int infrared = w->infrared && !sw_look;
    /* DX5DRAW's material palette is rebuilt from PALG slot 0 (0x100b8e40).
     * Infrared tints these RGB entries through the vertices. */
    const uint8_t (*material_pal)[3] = sw_look ? w->pal : w->no_textures ? w->flat_pal : w->normal_pal;
    /* fog (0x1004b93a, called from 0x1004bad6 with the vertex's view depth, +8): visibility 1 up to density Z, falling
     * linearly to 0 at the far distance, times the height terms (fog_vis, fog_eye); only with fogswitch on */
    const skygnd *sg = &w->sky;
    float fog_far = far2;
    int fog_on = sg->found && (sw_look ? sg->fogswitch > 0 : sg->fogswitch != 0);
    float fog_factor = fog_on ? fog_eye(w, cam->y, 255.0f) : 0.0f;
    t->fog_rgb = 0xff000000u | ((uint32_t)sg->fogcolor[0] << 16) | ((uint32_t)sg->fogcolor[1] << 8) | (uint32_t)sg->fogcolor[2];
    g_near = w->near_z > 0 ? w->near_z : NEAR_640;
    if (map || low_light) raster_clear(t, 0xff000000u);
    else draw_horizon(w, t, cam, f);
    for (int i = 0; i < w->ninst; i++) {
        const instance *in = &w->inst[i];
        if (in->hidden || (low_light && in->fx)) continue;
        g_near = in->close ? 8.0f : w->near_z > 0 ? w->near_z : NEAR_640;
        float dx = in->x - cam->x, dz = in->z - cam->z;
        if (!map && !in->ground && dx * dx + dz * dz > far2 * far2) continue;
        /* detail level (0x10090750): the last level whose switch distance, times the view's detail scale, the
         * object's depth reaches. The depth is the object's bounding-box centre along the view direction (0x10078797:
         * (centre - eye) . forward); the scale is (focal length) / (160 * detail), detail 1 (high, 0x101244f8) or
         * 2 (0x100b8496: +0xb8 = half width * zoom / (detail * 160), half width * zoom being +0x94, the focal length). A first level with distance 0 never switches. */
        int mi = in->mesh;
        if (in->nlod > 1 && in->mesh >= 0 && in->lod_dist[0] != 0.0f) {
            const mesh *m0 = &w->meshes[in->mesh];
            float c[3] = {(m0->min[0] + m0->max[0]) * 0.5f, (m0->min[1] + m0->max[1]) * 0.5f,
                          (m0->min[2] + m0->max[2]) * 0.5f}, cw[3];
            if (in->has_m) {
                for (int a = 0; a < 3; a++) cw[a] = in->m[a * 3] * c[0] + in->m[a * 3 + 1] * c[1] + in->m[a * 3 + 2] * c[2];
            } else {
                cw[0] = c[0] * in->rc + c[2] * in->rs; cw[2] = -c[0] * in->rs + c[2] * in->rc; cw[1] = c[1];
            }
            float px = cw[0] + in->x - cam->x, py = cw[1] + in->y - cam->y, pz = cw[2] + in->z - cam->z;
            float depth = py * sp + (px * sy + pz * cy) * cp;
            float scale = f / (160.0f * t->sample_scale);
            for (int k = 1; k < in->nlod; k++)
                if (depth >= scale * in->lod_dist[k]) mi = in->lod_mesh[k];
                else break;
        }
        if (mi < 0) continue;
        const mesh *ms = &w->meshes[mi];
        if (map) {
            if (in->fx || in->close) continue;
            /* 0x10078797 culls object bounds before 0x10078928 projects the whole polygon. */
            float radius = 0.0f;
            for (int k = 0; k < 3; k++) radius += fmaxf(fabsf(ms->min[k]), fabsf(ms->max[k]));
            if (fabsf(dx) > map_half_width + radius || fabsf(dz) > map_half_height + radius ||
                in->y - radius > cam->y || in->y + radius < cam->y - far2) continue;
            map_mesh(w, t, in, ms, dx, dz, scale);
            continue;
        }
        if (!ms->nverts) continue;
        /* effects: the models are flat quads (x, y) facing +z. Every frame the sim turns each visible effect (and
         * the other objects of render types 0x10 / 0x60) about y towards the eye (0x10037fcc: yaw =
         * atan2(eye x - x, eye z - z), 0x1006f4ee; pitch 0), so the quad's face points at the camera's position. (In
         * view mode 4 they get yaw 180, pitch -45 instead; the port has no such view.) */
        float irc = in->rc, irs = in->rs;
        if (in->fx) {
            float ex = cam->x - in->x, ez = cam->z - in->z, r = sqrtf(ex * ex + ez * ez);
            if (r > 0.0f) { irs = ex / r; irc = ez / r; } else { irs = 0.0f; irc = 1.0f; }
        }
        /* Reject the entire rotated sphere against the view planes before transforming or lighting its vertices. */
        const float *centre = ms->centre;
        float bound[3] = {centre[0] * irc + centre[2] * irs, centre[1], centre[2] * irc - centre[0] * irs};
        if (in->has_m)
            for (int k = 0; k < 3; k++)
                bound[k] = in->m[k * 3] * centre[0] + in->m[k * 3 + 1] * centre[1] + in->m[k * 3 + 2] * centre[2];
        float bx = bound[0] + dx, by = bound[1] + in->y - cam->y, bz = bound[2] + dz;
        float forward = bx * sy + bz * cy;
        float x = bx * cy - bz * sy, y = by * cp - forward * sp, z = by * sp + forward * cp;
        /* Allow for rounding when model vertices and the bound take slightly different transform paths. */
        float radius = ms->radius * 1.001f + 1.0f;
        if (z + radius < g_near ||
            fabsf(cr * x + sr * y) - side_x * z > side_x_length * radius ||
            fabsf(cr * y - sr * x) - side_y * z > side_y_length * radius) continue;

        if (ms->nverts > w->draw_capacity) {
            vview *grown = realloc(w->draw_vertices, (size_t)ms->nverts * (sizeof *grown + 3 * sizeof(float)));
            if (!grown) continue;
            w->draw_vertices = grown;
            w->draw_capacity = ms->nverts;
        }
        vview *vv = w->draw_vertices;
        float (*wpos)[3] = (float (*)[3])(vv + w->draw_capacity);
        for (int j = 0; j < ms->nverts; j++) {
            const wtb_vertex *v = &ms->v[j];
            /* model -> world: yaw about y (or the full turn), then translate */
            float wx, wy, wz;
            if (in->has_m) {
                wx = in->m[0] * v->x + in->m[1] * v->y + in->m[2] * v->z + in->x;
                wy = in->m[3] * v->x + in->m[4] * v->y + in->m[5] * v->z + in->y;
                wz = in->m[6] * v->x + in->m[7] * v->y + in->m[8] * v->z + in->z;
            } else {
                wx = v->x * irc + v->z * irs + in->x;
                wz = -v->x * irs + v->z * irc + in->z;
                wy = v->y + in->y;
            }
            /* world -> view */
            float px = wx - cam->x, py = wy - cam->y, pz = wz - cam->z;
            float x1 = px * cy - pz * sy, z1 = px * sy + pz * cy;
            float y2 = py * cp - z1 * sp, z2 = py * sp + z1 * cp;
            world_view_roll(cam, &x1, &y2);
            /* 0x1004bad6 caches the illumination once per vertex. The fog factor also stays fixed for this draw. */
            vv[j] = (vview){.x = x1, .y = y2, .z = z2, .u = v->u, .v = v->v, .lr = -1.0f, .intensity = -1};
            if (w->dyn_lights && w->nflash) vv[j].flash = flash_at(w, wx, wy, wz);
            vv[j].f = fog_on ? (float)((int)(fog_vis(w, z2, wy, fog_far) * fog_factor) & 0xff) / 255.0f : 1.0f;
            wpos[j][0] = wx; wpos[j][1] = wy; wpos[j][2] = wz;
        }
        if (low_light) {
            int index = in->close ? 23 : in->vision_colour ? in->vision_colour : 1;
            const uint8_t *p = w->normal_pal[index];
            uint32_t colour = 0xff000000u | (uint32_t)(p[0] & 0xfc) << 16 | (uint32_t)(p[1] & 0xfc) << 8 | (p[2] & 0xfc);
            low_light_mesh(t, ms, vv, f, far2, colour);
            continue;
        }
        /* the point lights in the object's model space (0x1004b44a: M^T (light - the object's position)); they light
         * a polygon in the SOFTWARE look with the fog off (0x1014b9b0, SKYGND's fogswitch), in 3D every polygon but
         * the sequences' (0x1004bad6) */
        int plit = w->dyn_lights && w->nlight > 0 &&
                   (sw_look ? !(sg->found && sg->fogswitch > 0) : (w->d3d_grey && sg->found));
        float lm[WORLD_LIGHTS][3];
        for (int k = 0; plit && k < w->nlight; k++) {
            const float dx = w->light[w->light_order[k]].x - in->x, dy = w->light[w->light_order[k]].y - in->y,
                        dz = w->light[w->light_order[k]].z - in->z;
            if (in->has_m) {
                lm[k][0] = in->m[0] * dx + in->m[3] * dy + in->m[6] * dz;
                lm[k][1] = in->m[1] * dx + in->m[4] * dy + in->m[7] * dz;
                lm[k][2] = in->m[2] * dx + in->m[5] * dy + in->m[8] * dz;
            } else {
                lm[k][0] = irc * dx - irs * dz; lm[k][1] = dy; lm[k][2] = irs * dx + irc * dz;
            }
        }
        for (int j = 0; j < ms->npolys; j++) {
            const mesh_poly *q = &ms->p[j];
            int flat = w->no_textures && q->flat_band >= 0;
            int material = q->word < 0 ? -1 : q->word >> 12;
            int unlit = material == 0;
            int ramp = flat ? q->flat_band : material == 1 ? q->word >> 4 & 0xf0 : -1;
            int grey = !sw_look && w->d3d_grey && w->sky.found && (q->tex >= 0 || q->anim >= 0);
            int scalar = !q->seq && !unlit && (ramp >= 0 || sw_look || grey), needs_lights = 0;
            for (int k = 0; plit && scalar && k < q->n; k++)
                if (vv[q->idx[k]].intensity < 0) { needs_lights = 1; break; }
            vview pin[WTB_MAX_POLY], pout[WTB_MAX_POLY * 2];
            poly_lights pl;
            pl.n = 0;
            for (int k = 0; needs_lights && k < w->nlight; k++) {
                /* 0x1004b7f3: a vertex within the light's box */
                const int L = w->light_order[k];
                const float r = w->light[L].radius;
                int in_box = 0;
                for (int e = 0; e < q->n && !in_box; e++) {
                    const float *pw = wpos[q->idx[e]];
                    in_box = pw[0] <= w->light[L].x + r && w->light[L].x - r <= pw[0] &&
                             pw[1] <= w->light[L].y + r && w->light[L].y - r <= pw[1] &&
                             pw[2] <= w->light[L].z + r && w->light[L].z - r <= pw[2];
                }
                if (!in_box) continue;
                const wtb_vertex *v0 = &ms->v[q->idx[0]];
                pl.d0[pl.n][0] = lm[k][0] - v0->x; pl.d0[pl.n][1] = lm[k][1] - v0->y; pl.d0[pl.n][2] = lm[k][2] - v0->z;
                pl.near_[pl.n] = fabsf(pl.d0[pl.n][0]) < 1e-7f && fabsf(pl.d0[pl.n][1]) < 1e-7f &&
                                 fabsf(pl.d0[pl.n][2]) < 1e-7f;
                pl.n++;
            }
            for (int k = 0; k < q->n; k++) {
                const wtb_vertex *mv = &ms->v[q->idx[k]];
                vview *vertex = &vv[q->idx[k]];
                if (scalar && vertex->intensity < 0) {
                    const float *wp = wpos[q->idx[k]];
                    vertex->intensity = sw_look ?
                        software_L(w, in, mv, vertex->z, cam->y, fog_far, &pl, wp) :
                        d3d_intensity(w, in, mv, &pl, wp);
                }
                if (ramp < 0 && !unlit && !q->seq && !grey && vertex->lr < 0.0f)
                    light_vertex(w, in, mv, vertex);
                pin[k] = *vertex;
                if (q->seq) {
                    /* an animated sequence's polygon (MLT type 3, draw kind 0x3000): the shading step passes its
                     * word through unlit (0x10026610), and it is drawn by 0x1008700c: the vertex colour the view's
                     * tint (0x10118198: white, green in night vision), intensity 0x80 in software (table row 16,
                     * the identity row) and 0xff in 3D, no fog (+0x18 = 0xff000000), each u / v put at 0.01 or
                     * 0.99 by which side of 0.5 it is (so a frame is drawn whole). Its vertex alpha byte is 200 (+0x17),
                     * but DX5DRAW never sets the texture blend (render state 0x15), so Direct3D 5's default,
                     * MODULATE, takes the alpha from the texture when it has one - and every texture is a 4444
                     * surface there (0x10005690): the vertex's 200 has no effect, and the texel's alpha blends as
                     * for any polygon (render mode 8). */
                    pin[k].lr = pin[k].lg = pin[k].lb = 1.0f;
                    pin[k].lum = (1.0f - 128.0f / 255.0f) * 31.0f;
                    pin[k].u = pin[k].u <= 0.5f ? 0.01f : 0.99f;
                    pin[k].v = pin[k].v <= 0.5f ? 0.01f : 0.99f;
                    pin[k].f = 1.0f;
                    continue;
                }
                if (unlit) {
                    pin[k].lr = pin[k].lg = pin[k].lb = pin[k].f = 1.0f;
                    pin[k].lum = 0.0f;
                } else if (ramp >= 0) {
                    /* Mode 0x1000 adds each vertex's light row to the palette ramp (0x1008c0fe).
                     * The first vertex's 0..7 shade in the draw word is unused by this callback. */
                    unsigned scale = flat ? 255 : q->word & 0xff;
                    int row = light_row(vertex->intensity, scale, w->no_textures ? 0 : 4);
                    int index = ramp + damage_light(w, in, row);
                    const uint8_t *p = material_pal[index < 256 ? index : 255];
                    pin[k].lr = (float)(p[0] & 0xfc) / 255.0f;
                    pin[k].lg = (float)(p[1] & 0xfc) / 255.0f;
                    pin[k].lb = (float)(p[2] & 0xfc) / 255.0f;
                    if (sw_look) pin[k].f = 1.0f;
                    pin[k].lum = 0.0f;
                } else {
                    int row = scalar ? damage_light(w, in, light_row(vertex->intensity, 255, 4)) : 0;
                    if (grey) {
                        int intensity = row << 3 | 7;
                        float light = (float)(255 * intensity >> 8) / 255.0f;
                        /* Apply vehicle lighting in a linear range. Gamma-encoded TEX colours
                         * can take the square root of the light as an approximation to sRGB. */
                        if (in->vehicle) light = sqrtf(light);
                        pin[k].lr = pin[k].lg = pin[k].lb = light;
                    }
                    pin[k].lum = sw_look ? software_luma(row) : 0.0f;
                }
            }
            int m = clip_near(pin, q->n, pout);
            if (m < 3) continue;
            raster_vertex rv[WTB_MAX_POLY * 2];
            for (int k = 0; k < m; k++) {
                const vview *v = &pout[k];
                float iw = 1.0f / v->z;
                rv[k].x = (float)t->w * 0.5f + v->x * f * iw;
                rv[k].y = (float)t->h * 0.5f - v->y * f * iw;
                rv[k].iw = iw; rv[k].u = v->u; rv[k].v = v->v;
                rv[k].r = v->lr; rv[k].g = v->lg; rv[k].b = v->lb; rv[k].fog = v->f;
                rv[k].lum = v->lum;
            }
            const mission_obj *task = in->colour_task;
            int palette_index = -1;
            if (task) {
                long step = (long)(w->scene_ticks / (float)task->colour_period);
                palette_index = task->colour_cycle[(step + j) % task->colour_count];
            }
            int ti = flat || task ? -1 : q->tex;
            if (!task && q->anim >= 0) {
                const world_anim *a = &w->anims[q->anim];
                /* An effect restarts its record's sequence at frame 0 when it starts (0x1001b3a1: 0x1000204c, then
                 * 0x10001ffe with its type's mode); the sequences step a frame every 0xb5 / rate ticks
                 * (0x10001725). Mode 1 loops; mode 2 makes one pass and then stops (mode 0), and a stopped
                 * sequence's polygons aren't drawn (0x100021e1 hands back no texture), so the effect vanishes. Other
                 * sequences loop by the clock (0x100bef4c starts them in mode 1), their start the clock at the first
                 * tick that sees them (0x10001725: +0x6a set when 0), i.e. the mission's start. All effects of a type
                 * share their record's sequence, so a new one restarts the others' too: every instance of the
                 * sequence shows the latest-started one's frame (`lead`). */
                const instance *src = in;
                if (in->fx && a->lead >= 0 && a->lead < w->ninst && w->inst[a->lead].fx && !w->inst[a->lead].hidden)
                    src = &w->inst[a->lead];
                long fr = (long)((in->fx ? src->fx_age : w->sky_ticks) / a->ticks_per_frame);
                if (in->fx && (src->fx_seq == 0 || (src->fx_seq == 2 && fr >= a->n))) continue;
                ti = a->tex[fr % a->n];
            }
            const raster_texture *tx = NULL;
            if (ti >= 0) {
                if (sw_look) {
                    /* No XEL: the software renderer draws nothing (0x100021e1 loads type "XEL" only). Patch 1.2
                     * retextured the effects (gearxpl1.mlt: FXBOOM, FXFIRE ... as TEX only, no XEL shipped; its
                     * .mlu / .tlu files are read by nothing in the binaries), so in the original's software look the
                     * patched effects aren't drawn, and neither are they here. */
                    tx = software_texture(w, ti);
                    if (!tx) continue;
                } else {
                    tx = w->texs[ti].px ? &w->texs[ti].rt : NULL;
                }
            }
            uint32_t col = q->color;
            if (palette_index >= 0) {
                const uint8_t *p = w->pal[palette_index];
                col = 0xff000000u | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
                for (int k = 0; k < m; k++) rv[k].r = rv[k].g = rv[k].b = rv[k].fog = 1.0f;
            } else if (ramp >= 0) {
                col = 0xffffffffu;
            } else if (unlit || (sw_look && material == 4)) {
                int ix = q->word >> 4 & 0xf0;
                if (unlit) ix |= q->word >> 4 & 15;
                else {
                    int row = light_row(vv[q->idx[0]].intensity, q->word & 0xff, w->no_textures ? 0 : 4);
                    ix |= damage_light(w, in, (row * 7 + 15) / 31);
                }
                const uint8_t *p = material_pal[ix];
                col = 0xff000000u | (uint32_t)(p[0] & 0xfc) << 16 | (uint32_t)(p[1] & 0xfc) << 8 | (p[2] & 0xfc);
                for (int k = 0; k < m; k++) { rv[k].r = rv[k].g = rv[k].b = 1.0f; rv[k].fog = 1.0f; }
            }
            if (infrared) for (int k = 0; k < m; k++) {
                rv[k].r *= infrared_tint;
                rv[k].b *= infrared_tint;
            }
            for (int k = 1; k + 1 < m; k++) raster_triangle(t, &rv[0], &rv[k], &rv[k + 1], tx, col);
            if (w->dyn_lights && w->nflash && !unlit && !q->seq && !in->fx && !infrared)
                draw_flash(t, rv, pout, m);
        }
    }
}

void world_draw(world *w, raster_target *t, const camera *cam)
{
    draw_scene(w, t, cam, 0.0f, 0);
}

static void shadow_polygon(raster_target *t, const camera *cam, float focal, const vview *points, int n,
                           const raster_depth_plane *plane, int opaque)
{
    vview clipped[WTB_MAX_POLY * 2];
    raster_vertex screen[WTB_MAX_POLY * 2];
    n = clip_near(points, n, clipped);
    for (int k = 0; k < n; k++) {
        float iw = 1.0f / clipped[k].z;
        float px = clipped[k].x, py = clipped[k].y;
        world_view_roll(cam, &px, &py);
        screen[k] = (raster_vertex){.x = t->w * 0.5f + px * focal * iw,
                                    .y = t->h * 0.5f - py * focal * iw};
    }
    for (int k = 1; k + 1 < n; k++) raster_shadow_triangle(t, &screen[0], &screen[k], &screen[k + 1], plane, opaque);
}

typedef struct { float x, z; } shadow_point;
typedef struct {
    raster_target *target;
    const camera *cam;
    float cy, sy, cp, sp, focal;
} shadow_view;
typedef struct {
    float origin_y, slope_x, slope_z;
    const shadow_point *edges;   /* a counterclockwise terrain triangle in camera-relative XZ */
    raster_depth_plane plane;
} shadow_surface;

static void shadow_depth(const shadow_view *v, shadow_surface *s)
{
    /* Convert the receiver equation y - slope_x * x - slope_z * z = origin_y
     * from camera-relative world coordinates to the rolled view. */
    float nx = s->slope_z * v->sy - s->slope_x * v->cy;
    float slope = s->slope_x * v->sy + s->slope_z * v->cy;
    float ny = v->cp + slope * v->sp, nz = v->sp - slope * v->cp;
    world_view_roll(v->cam, &nx, &ny);
    float scale = 1.0f / (v->focal * s->origin_y);
    s->plane.dx = nx * scale;
    s->plane.dy = -ny * scale;
    s->plane.origin = nz / s->origin_y - s->plane.dx * (v->target->w * 0.5f) -
                      s->plane.dy * (v->target->h * 0.5f);
}

static float shadow_edge(shadow_point a, shadow_point b, shadow_point p)
{
    return (b.x - a.x) * (p.z - a.z) - (b.z - a.z) * (p.x - a.x);
}

static void shadow_project(const shadow_view *v, const shadow_surface *s, const shadow_point *xz, int n)
{
    vview points[WTB_MAX_POLY];
    for (int i = 0; i < n; i++) {
        float y = s->origin_y + s->slope_x * xz[i].x + s->slope_z * xz[i].z;
        float ahead = xz[i].x * v->sy + xz[i].z * v->cy;
        points[i] = (vview){.x = xz[i].x * v->cy - xz[i].z * v->sy,
                            .y = y * v->cp - ahead * v->sp, .z = y * v->sp + ahead * v->cp};
    }
    shadow_polygon(v->target, v->cam, v->focal, points, n, &s->plane, !s->edges);
}

static void shadow_stamp(const shadow_view *v, const shadow_surface *s, const shadow_point *xz, int n)
{
    if (!s->edges) { shadow_project(v, s, xz, n); return; }
    /* The source may be concave. Clip each triangle from its render fan to the three receiver edges. */
    for (int k = 1; k + 1 < n; k++) {
        shadow_point work[2][6] = {{xz[0], xz[k], xz[k + 1]}};
        int count = 3, src = 0;
        for (int e = 0; e < 3 && count >= 3; e++) {
            shadow_point a = s->edges[e], b = s->edges[(e + 1) % 3];
            shadow_point *in = work[src], *out = work[1 - src];
            int used = 0;
            shadow_point prev = in[count - 1];
            float dp = shadow_edge(a, b, prev);
            for (int i = 0; i < count; i++) {
                shadow_point p = in[i];
                float d = shadow_edge(a, b, p);
                if ((dp < 0 && d > 0) || (dp > 0 && d < 0)) {
                    float fraction = dp / (dp - d);
                    out[used++] = (shadow_point){prev.x + (p.x - prev.x) * fraction, prev.z + (p.z - prev.z) * fraction};
                }
                if (d >= 0) out[used++] = p;
                dp = d;
                prev = p;
            }
            count = used;
            src = 1 - src;
        }
        if (count >= 3) shadow_project(v, s, work[src], count);
    }
}

static int shadow_part(const world *w, int id)
{
    return id >= 0 && id < w->ninst && !w->inst[id].hidden && w->inst[id].mesh >= 0;
}

static void vehicle_silhouette(const world *w, const shadow_view *v, const shadow_surface *s,
                               float x, float z, float square, const int *parts, int count)
{
    if (square > 0) {
        shadow_point corners[] = {{x - square, z - square}, {x + square, z - square},
                                  {x + square, z + square}, {x - square, z + square}};
        shadow_stamp(v, s, corners, 4);
        return;
    }
    for (int i = 0; i < count; i++) {
        if (!shadow_part(w, parts[i])) continue;
        const instance *in = &w->inst[parts[i]];
        const mesh *ms = &w->meshes[in->mesh];
        float dx = in->x - v->cam->x, dz = in->z - v->cam->z;
        for (int j = 0; j < ms->npolys; j++) {
            const mesh_poly *p = &ms->p[j];
            if (p->seq) continue;
            shadow_point xz[WTB_MAX_POLY];
            for (int k = 0; k < p->n; k++) {
                const wtb_vertex *vertex = &ms->v[p->idx[k]];
                xz[k] = in->has_m ?
                    (shadow_point){dx + (in->m[0] * vertex->x + in->m[1] * vertex->y + in->m[2] * vertex->z),
                                   dz + (in->m[6] * vertex->x + in->m[7] * vertex->y + in->m[8] * vertex->z)} :
                    (shadow_point){dx + (in->rc * vertex->x + in->rs * vertex->z),
                                   dz + (in->rc * vertex->z - in->rs * vertex->x)};
            }
            shadow_stamp(v, s, xz, p->n);
        }
    }
}

static void terrain_shadow(const world *w, const shadow_view *v, float x, float z, float square, const int *parts, int count)
{
    float left = x - square, right = x + square, near = z - square, far = z + square;
    if (square == 0) {
        for (int k = 0; k < count; k++) {
            if (!shadow_part(w, parts[k])) continue;
            const instance *in = &w->inst[parts[k]];
            const mesh *ms = &w->meshes[in->mesh];
            float dx = in->x - v->cam->x, dz = in->z - v->cam->z, extent = sqrtf(ms->ray_extent2);
            left = fminf(left, dx - extent); right = fmaxf(right, dx + extent);
            near = fminf(near, dz - extent); far = fmaxf(far, dz + extent);
        }
    }
    for (int i = 0; i < w->nground; i++) {
        const instance *in = &w->inst[i];
        if (in->hidden) continue;
        const mesh *ms = &w->meshes[in->mesh];
        float dx = v->cam->x, dy = v->cam->y, dz = v->cam->z;
        float lo[3], hi[3];
        ground_bounds(in, ms, lo, hi);
        if (hi[0] - dx < left || lo[0] - dx > right || hi[2] - dz < near || lo[2] - dz > far) continue;
        for (int j = 0; j < ms->npolys; j++) {
            const mesh_poly *p = &ms->p[j];
            float a[3];
            ground_vertex(in, &ms->v[p->idx[0]], a);
            for (int k = 1; k + 1 < p->n; k++) {
                float b[3], c[3];
                ground_vertex(in, &ms->v[p->idx[k]], b);
                ground_vertex(in, &ms->v[p->idx[k + 1]], c);
                shadow_point edges[] = {{a[0] - dx, a[2] - dz}, {b[0] - dx, b[2] - dz}, {c[0] - dx, c[2] - dz}};
                if ((edges[0].x < left && edges[1].x < left && edges[2].x < left) ||
                    (edges[0].x > right && edges[1].x > right && edges[2].x > right) ||
                    (edges[0].z < near && edges[1].z < near && edges[2].z < near) ||
                    (edges[0].z > far && edges[1].z > far && edges[2].z > far)) continue;
                float area = shadow_edge(edges[0], edges[1], edges[2]);
                if (fabsf(area) < 1e-6f) continue;
                float bx = b[0] - a[0], bz = b[2] - a[2], by = b[1] - a[1];
                float cx = c[0] - a[0], cz = c[2] - a[2], cy = c[1] - a[1];
                shadow_surface s = {.slope_x = (by * cz - cy * bz) / area,
                                    .slope_z = (cy * bx - by * cx) / area, .edges = edges};
                /* A small lift keeps the shadow above the actual receiving surface without covering the vehicle. */
                s.origin_y = a[1] - dy + 1.0f - s.slope_x * edges[0].x - s.slope_z * edges[0].z;
                if (s.origin_y >= -1e-6f) continue;
                if (area < 0) { shadow_point tmp = edges[1]; edges[1] = edges[2]; edges[2] = tmp; }
                shadow_depth(v, &s);
                vehicle_silhouette(w, v, &s, x, z, square, parts, count);
            }
        }
    }
}

void world_draw_vehicle_shadow(const world *w, raster_target *t, const camera *cam,
                               float x, float z, int vclass, const int *parts, int count)
{
    float dx = x - cam->x, dz = z - cam->z, far = world_far(w);
    float distance2 = dx * dx + dz * dz;
    if (distance2 > far * far) return;
    shadow_view v = {.target = t, .cam = cam, .focal = world_focal(cam, t->h),
                     .cy = cosf(cam->yaw * PI_F / 180.0f), .sy = sinf(cam->yaw * PI_F / 180.0f),
                     .cp = cosf(cam->pitch * PI_F / 180.0f), .sp = sinf(cam->pitch * PI_F / 180.0f)};
    float forward = dx * v.sy + dz * v.cy;
    if (forward < -5000.0f && fabsf(cam->pitch) < 45.0f) return;
    int visible = 0;
    for (int k = 0; k < count; k++)
        if (shadow_part(w, parts[k])) { visible = 1; break; }
    if (!visible) return;
    g_near = w->near_z > 0.0f ? w->near_z : NEAR_640;

    /* 0x10098800 uses a square for infantry and distant gears. In 3D, select by range so looking
     * sideways can never change a nearby shadow's detail. */
    int distant = w->software ? forward > 3500.0f : distance2 > 3500.0f * 3500.0f;
    float square = 0;
    if (vclass == 9 || (vclass == 1 && distant)) {
        square = world_object_radius(w, parts[0], NULL);
        if (square <= 0) return;
    }
    if (!w->software) {
        terrain_shadow(w, &v, dx, dz, square, parts, count);
        return;
    }

    /* Keep the Software look's flat black shadow on its original horizontal plane. */
    int found;
    float floor = world_ground_height(w, x, z, &found);
    if (!found || cam->y <= floor) return;
    shadow_surface s = {.origin_y = floor + (square > 0 ? 10.0f : 15.0f) - cam->y};
    if (fabsf(s.origin_y) < 1e-6f) return;
    shadow_depth(&v, &s);
    vehicle_silhouette(w, &v, &s, dx, dz, square, parts, count);
}

void world_draw_low_light(world *w, raster_target *t, const camera *cam)
{
    draw_scene(w, t, cam, 0.0f, 1);
}

void world_draw_map(world *w, raster_target *t, float x, float z, float range)
{
    if (range <= 0.0f) return;
    camera cam = {.x = x, .y = range, .z = z, .pitch = -90.0f, .fov = 90.0f};
    draw_scene(w, t, &cam, range, 0);
}

int world_map_project(int w, int h, float range, float dx, float dz, float *sx, float *sy)
{
    if (range <= 0.0f) return 0;
    float scale = map_scale(h, range);
    *sx = (float)w * 0.5f + dx * scale;
    *sy = (float)h * 0.5f - dz * scale;
    return *sx >= 0 && *sy >= 0 && *sx < (float)w && *sy < (float)h;
}

int world_music(const world *w)
{
    /* the sim reads the number after the name's first five characters ("track") with %d */
    if (strlen(w->m.music) <= 5) return -1;
    return atoi(w->m.music + 5);
}

int world_add_object(world *w, const char *model, float x, float y, float z, float yaw)
{
    int mi = load_mesh(w, model);
    if (mi < 0) return -1;
    int id = w->ninst;
    instance *in = append_instance(w);
    if (!in) return -1;
    in->mesh = mi;
    in->map_colour = 1;
    {
        static const float one[3] = {1, 1, 1};
        load_lods(w, in, model, one);
    }
    in->x = x; in->y = y; in->z = z;
    in->rs = sinf(yaw * PI_F / 180.0f); in->rc = cosf(yaw * PI_F / 180.0f);
    return id;
}

int world_replacement_part(world *w, const char *model)
{
    int mesh_id = load_mesh(w, model);
    if (mesh_id < 0) return -1;
    for (int i = w->nground; i < w->ninst; i++) {
        instance *in = &w->inst[i];
        if (in->discarded_part && in->hidden && in->mesh == mesh_id) {
            in->discarded_part = 0;
            in->damage_light = 0;
            return i;
        }
    }
    return world_add_object(w, model, 0, 0, 0, 0);
}

void world_discard_vehicle_part(world *w, int id)
{
    if (id >= 0 && id < w->ninst) w->inst[id].discarded_part = 1;
}

void world_map_side(world *w, int id, int side, int structure)
{
    static const uint8_t colour[2][3] = {{0x0c, 0x04, 0x14}, {0x0f, 0x07, 0xf5}};
    if (id >= 0 && id < w->ninst) {
        w->inst[id].map_colour = colour[structure != 0][side >= 0 && side < 3 ? side : 2];
        w->inst[id].vision_colour = 23;  /* 0x1002683c: a vehicle's unmarked parts and structures are blue. */
        w->inst[id].vehicle = !structure;
    }
}

void world_move_object(world *w, int id, float x, float y, float z, float yaw)
{
    if (id < 0 || id >= w->ninst) return;
    instance *in = &w->inst[id];
    in->x = x; in->y = y; in->z = z;
    in->rs = sinf(yaw * PI_F / 180.0f); in->rc = cosf(yaw * PI_F / 180.0f);
}

int world_add_effect(world *w, const char *model)
{
    int id = world_add_object(w, model, 0, 0, 0, 0);
    if (id < 0) return -1;
    w->inst[id].fx = 1;
    w->inst[id].hidden = 1;
    return id;
}

void world_set_effect(world *w, int id, int on, float x, float y, float z, float age_ticks, int seq)
{
    if (id < 0 || id >= w->ninst) return;
    instance *in = &w->inst[id];
    if (on && in->fx && (in->hidden || age_ticks < in->fx_age)) {
        /* a (re)start: its sequences restart for every effect sharing them (0x1000204c) */
        const mesh *ms = in->mesh >= 0 && in->mesh < w->nmeshes ? &w->meshes[in->mesh] : NULL;
        for (int k = 0; ms && k < ms->npolys; k++)
            if (ms->p[k].anim >= 0) w->anims[ms->p[k].anim].lead = id;
    }
    in->hidden = !on;
    in->x = x; in->y = y; in->z = z;
    in->fx_age = age_ticks;
    in->fx_seq = seq;
}

void world_set_object_matrix(world *w, int id, const float m[9])
{
    if (id < 0 || id >= w->ninst) return;
    instance *in = &w->inst[id];
    for (int k = 0; k < 9; k++) in->m[k] = m[k];
    in->has_m = 1;
    in->fx = 0;   /* a solid object: lit, not turned to the view */
}

void world_show_object(world *w, int id, int on)
{
    if (id < 0 || id >= w->ninst) return;
    int last = id + w->inst[id].wreck_parts;
    for (int i = id; i <= last; i++) w->inst[i].hidden = !on;
}

void world_set_damage_light(world *w, int id, int level)
{
    if (id < 0 || id >= w->ninst) return;
    w->inst[id].damage_light = (uint8_t)level;
}

const mission *world_mission(const world *w) { return &w->m; }

int world_object_bounds(const world *w, int id, float mn[3], float mx[3])
{
    if (id < 0 || id >= w->ninst) return -1;
    const mesh *ms = &w->meshes[w->inst[id].mesh];
    for (int k = 0; k < 3; k++) { mn[k] = ms->min[k]; mx[k] = ms->max[k]; }
    return 0;
}

static float mesh_radius(const world *w, int mi, float centre[3])
{
    const mesh *ms = &w->meshes[mi];
    float r = ms->radius;
    if (ms->name[0] == 'w' || ms->name[0] == 'W') r /= 2.0f;
    else {
        char up[sizeof ms->name];
        size_t k = 0;
        for (; ms->name[k] && k + 1 < sizeof up; k++) up[k] = (char)toupper((unsigned char)ms->name[k]);
        up[k] = 0;
        if (strstr(up, "ENBP")) r /= 1.5f;
    }
    if (centre) memcpy(centre, ms->centre, sizeof ms->centre);
    return r;
}

float world_object_radius(const world *w, int id, float centre[3])
{
    if (id < 0 || id >= w->ninst || w->inst[id].mesh < 0) return 0;
    return mesh_radius(w, w->inst[id].mesh, centre);
}

float world_object_sphere(const world *w, int id, float centre[3])
{
    if (id < 0 || id >= w->ninst || w->inst[id].hidden || w->inst[id].mesh < 0) return -1.0f;
    const instance *in = &w->inst[id];
    float local[3], radius = mesh_radius(w, in->mesh, local);
    if (in->has_m) {
        for (int k = 0; k < 3; k++)
            centre[k] = in->m[3*k] * local[0] + in->m[3*k + 1] * local[1] + in->m[3*k + 2] * local[2];
    } else {
        centre[0] = in->rc * local[0] + in->rs * local[2];
        centre[1] = local[1];
        centre[2] = in->rc * local[2] - in->rs * local[0];
    }
    centre[0] += in->x;
    centre[1] += in->y;
    centre[2] += in->z;
    return radius;
}

const raster_texture *world_texture(world *w, const char *name)
{
    int i = load_texture(w, name);
    return i >= 0 && w->texs[i].rt.texels ? &w->texs[i].rt : NULL;
}

float world_far(const world *w)
{
    return (float)(w->m.view_distance > 0 ? w->m.view_distance : 50000) * 2.5f;
}

/* Shots in flight are objects (HGSIM 0x100c1152's HGBT branch, 0x100bb425, 0x100bd1e7, 0x1001aec9). The HGBT chunks
 * (gearsht1, in every mission's INCL tree) give a shot kind (+2, the weapon's +0x10: 0x38 .. 0x48) its model (the
 * name 29 bytes from the chunk's end: wstracer, wsbtracr, wssshell ... wshbazok) and a list of OBJ indices: a pool of
 * that many objects (40 tracers, 20 of the others) - a weapon whose kind has no free one doesn't fire. A shot's
 * object is turned once as it is fired (0x100bd1e7 -> 0x1009556a order 1: Z(0) * Y(yaw) * X(-pitch), yaw =
 * atan2(dx, dz), pitch = asin(dy) in degrees) and only moved after (0x100951d7); a guided one is turned again every
 * tick along its motion (0x1001aec9: order 0, Z(0) * X(-pitch) * Y(yaw); a lofted one's (+0x86 bits 0x20 and 1) with
 * yaw 0). In matrices, quaternion a * b is Ra Rb. */
static void shot_models_load(world *w)
{
    w->shot_loaded = 1;
    size_t len;
    uint8_t *d = hga_load(w->a, "gearsht1", "BWD", &len, NULL);
    if (!d) return;
    static bwd_chunk ch[256];
    int n = bwd_chunks(d, len, ch, 256);
    for (int i = 0; i < n && i < 256; i++) {
        if (strcmp(ch[i].tag, "HGBT") || ch[i].size < 40) continue;
        const uint8_t *q = ch[i].data;
        int kind = (int16_t)(q[2] | q[3] << 8);
        int last = (int16_t)(q[0] | q[1] << 8), first = (int16_t)(q[6] | q[7] << 8);
        if (kind < 0 || kind >= WORLD_SHOT_KINDS) continue;
        snprintf(w->shot_model[kind], sizeof w->shot_model[kind], "%.16s", (const char *)q + ch[i].size - 29);
        w->shot_cap[kind] = last >= first ? last - first + 1 : 0;
    }
    free(d);
}

/* the radius of the kind's model (the mesh's +0x50, the sim's sphere: 0x10003326), 0 if it has none */
float world_shot_radius(world *w, int kind)
{
    if (!w->shot_loaded) shot_models_load(w);
    if (kind < 0 || kind >= WORLD_SHOT_KINDS || !w->shot_model[kind][0]) return 0;
    int mi = load_mesh(w, w->shot_model[kind]);
    return mi >= 0 ? mesh_radius(w, mi, NULL) : 0;
}

int world_shot_capacity(world *w, int kind)
{
    if (!w->shot_loaded) shot_models_load(w);
    return kind >= 0 && kind < WORLD_SHOT_KINDS && w->shot_model[kind][0] ? w->shot_cap[kind] : 0;
}

void world_shot_matrix(const float dir[3], int guided, float m[9])
{
    const float d2r = PI_F / 180.0f;
    float l = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    float dy = l > 0 ? dir[1] / l : 0;
    if (dy > 1) dy = 1;
    if (dy < -1) dy = -1;
    float yaw = atan2f(dir[0], dir[2]) / d2r, pitch = -asinf(dy) / d2r;
    float cx = cosf(pitch * d2r), sx = sinf(pitch * d2r), cy = cosf(yaw * d2r), sy = sinf(yaw * d2r);
    const float rx[9] = {1, 0, 0, 0, cx, -sx, 0, sx, cx}, ry[9] = {cy, 0, sy, 0, 1, 0, -sy, 0, cy};
    const float *a = guided ? rx : ry, *b = guided ? ry : rx;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) m[i * 3 + j] = a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j] + a[i * 3 + 2] * b[6 + j];
}

void world_set_shots(world *w, const world_shot *s, int n)
{
    if (!w->shot_loaded) shot_models_load(w);
    int used[WORLD_SHOT_KINDS] = {0};
    for (int i = 0; i < n; i++) {
        int k = s[i].kind;
        if (k < 0 || k >= WORLD_SHOT_KINDS || !w->shot_model[k][0]) continue;
        if (used[k] == w->shot_npool[k]) {
            int id = world_add_object(w, w->shot_model[k], 0, 0, 0, 0);
            if (id < 0) { w->shot_model[k][0] = 0; continue; }
            int *np = realloc(w->shot_pool[k], (size_t)(w->shot_npool[k] + 1) * sizeof *np);
            if (!np) continue;
            w->shot_pool[k] = np;
            np[w->shot_npool[k]++] = id;
        }
        int id = w->shot_pool[k][used[k]++];
        instance *in = &w->inst[id];
        in->hidden = 0;
        in->vision_colour = 7;
        in->x = s[i].x; in->y = s[i].y; in->z = s[i].z;
        for (int a = 0; a < 9; a++) in->m[a] = s[i].m[a];
        in->has_m = 1;
        in->rs = s[i].m[2]; in->rc = s[i].m[0];
        float l = sqrtf(in->rs * in->rs + in->rc * in->rc);
        if (l > 1e-6f) { in->rs /= l; in->rc /= l; } else { in->rs = 0; in->rc = 1; }
    }
    for (int k = 0; k < WORLD_SHOT_KINDS; k++)
        for (int j = used[k]; j < w->shot_npool[k]; j++) w->inst[w->shot_pool[k][j]].hidden = 1;
}

/* 0x100275db / 0x100274d8 / 0x10027234: the cover points - scene objects whose flags (the OBJ's +0x34, & 0xf0) are
 * 0xd0 (kind 1) or 0xe0 (kind 2), the first 200 in scene order; each one's point is the object's position plus the
 * mean of its model's points as stored (not turned) */
int world_cover_points(const world *w, float (*out)[3], int *kind, int max)
{
    int n = 0;
    for (int o = 0; o < w->m.nobj && n < max && n < 200; o++) {
        unsigned f = w->m.obj[o].flags & 0xf0;
        if (f != 0xd0 && f != 0xe0) continue;
        int id = w->obj_inst[o];
        if (id < 0 || id >= w->ninst) continue;
        const instance *in = &w->inst[id];
        const mesh *ms = &w->meshes[in->mesh];
        float c[3] = {0, 0, 0};
        for (int i = 0; i < ms->nverts; i++) { c[0] += ms->v[i].x; c[1] += ms->v[i].y; c[2] += ms->v[i].z; }
        float k = ms->nverts > 0 ? 1.0f / (float)ms->nverts : 0;
        out[n][0] = in->x + c[0] * k; out[n][1] = in->y + c[1] * k; out[n][2] = in->z + c[2] * k;
        if (kind) kind[n] = f == 0xd0 ? 1 : 2;
        n++;
    }
    return n;
}

int world_cover_boxes(const world *w, float (*box)[6], int max)
{
    int n = 0;
    for (int o = 0; o < w->m.nobj && n < max && n < 200; o++) {
        unsigned f = w->m.obj[o].flags & 0xf0;
        if (f != 0xd0 && f != 0xe0) continue;
        int id = w->obj_inst[o];
        if (id < 0 || id >= w->ninst) continue;
        const instance *in = &w->inst[id];
        const mesh *ms = &w->meshes[in->mesh];
        float lo[3], hi[3];
        object_world_bounds(in, ms, lo, hi);
        for (int k = 0; k < 3; k++) {
            box[n][2 * k] = lo[k];
            box[n][2 * k + 1] = hi[k];
        }
        n++;
    }
    return n;
}

int world_has_shot_model(world *w, int kind)
{
    if (!w->shot_loaded) shot_models_load(w);
    return kind >= 0 && kind < WORLD_SHOT_KINDS && w->shot_model[kind][0];
}

void world_show_obj(world *w, int obj, int on)
{
    if (obj < 0 || obj >= w->m.nobj) return;
    w->m.obj[obj].hidden = !on;
    world_show_object(w, w->obj_inst[obj], on);
    for (int i = obj + 1; i < w->m.nobj; i++)   /* children come after their parent */
        if (w->m.obj[i].parent == obj) world_show_obj(w, i, on);
}

static void reveal_wreck(world *w, int obj, world_detach_part detach, void *ctx)
{
    mission_obj *o = &w->m.obj[obj];
    o->hidden = o->animated = 0;
    int id = w->obj_inst[obj];
    if (id >= 0) {
        int is_fragment = 0;
        for (int i = 0; detach && i < w->m.ntgt; i++) {
            const mission_target *gt = &w->m.tgt[i];
            if (gt->obj == obj && (gt->gflags & 0x8000)) { is_fragment = 1; break; }
        }
        int last = id + w->inst[id].wreck_parts;
        const float position[3] = {o->x, o->y, o->z};
        for (int i = id; i <= last; i++) {
            instance *in = &w->inst[i];
            in->hidden = 0;
            set_scene_pose(in, o);
            if (is_fragment) {
                in->solid = 0;
                in->motion_shape = MOTION_NONE;
                in->hidden = !detach(ctx, i, position, o->m);
            }
        }
    }
    for (int i = obj + 1; i < w->m.nobj; i++) {
        mission_obj *child = &w->m.obj[i];
        if (child->parent != obj) continue;
        memcpy(child->m, child->lm, sizeof child->m);
        place_scene_child(child, o);
        reveal_wreck(w, i, detach, ctx);
    }
}

void world_destroy_obj(world *w, int obj, int wreck, world_detach_part detach, void *ctx)
{
    if (obj < 0 || obj >= w->m.nobj) return;
    world_show_obj(w, obj, 0);
    if (wreck < 0 || wreck >= w->m.nobj) return;
    /* 0x1009d97e instantiates the replacement before copying the destroyed object's pose onto it. */
    const mission_obj *live = &w->m.obj[obj];
    mission_obj *remains = &w->m.obj[wreck];
    remains->x = live->x;
    remains->y = live->y;
    remains->z = live->z;
    memcpy(remains->m, live->m, sizeof remains->m);
    reveal_wreck(w, wreck, detach, ctx);
}

int world_obj_instance(const world *w, int obj)
{
    return obj >= 0 && obj < w->m.nobj ? w->obj_inst[obj] : -1;
}

unsigned world_object_flags(const world *w, int id)
{
    if (id < 0 || id >= w->ninst) return 0;
    for (int o = 0; o < w->m.nobj; o++) if (w->obj_inst[o] == id) return w->m.obj[o].flags;
    return 0;
}

int world_object_kind(const world *w, int id)
{
    if (id < 0 || id >= w->ninst) return -1;
    for (int o = 0; o < w->m.nobj; o++) {
        if (w->obj_inst[o] != id) continue;
        const mission_obj *ob = &w->m.obj[o];
        int k = ob->kind;
        if (k < 0 || k > 8) k = 4;
        if (!strncmp(ob->model, "tl1m", 4)) k = 8;
        return k;
    }
    return -1;
}

void world_set_solid(world *w, int id, int on)
{
    if (id >= 0 && id < w->ninst) w->inst[id].solid = on;
}

/* Moller-Trumbore: the segment o + t d, t in [0, 1] */
static int ray_tri(const float o[3], const float d[3], const float *a, const float *b, const float *c, float *t)
{
    float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
    float p[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
    float det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
    if (fabsf(det) < 1e-9f) return 0;
    float inv = 1.0f / det, s[3] = {o[0] - a[0], o[1] - a[1], o[2] - a[2]};
    float u = (s[0] * p[0] + s[1] * p[1] + s[2] * p[2]) * inv;
    if (u < 0 || u > 1) return 0;
    float q[3] = {s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2], s[0] * e1[1] - s[1] * e1[0]};
    float v = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) * inv;
    if (v < 0 || u + v > 1) return 0;
    float tt = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) * inv;
    if (tt < 0 || tt > 1) return 0;
    *t = tt;
    return 1;
}

/* Local-space bounds reject a segment before walking the mesh's polygons. */
static int box_segment(const float lo[3], const float hi[3], const float from[3], const float d[3],
                       float limit, float *distance, float normal[3])
{
    float enter = -INFINITY, leave = fminf(1.0f, limit);
    int axis = -1;
    for (int k = 0; k < 3; k++) {
        if (fabsf(d[k]) < 1e-6f) {
            if (from[k] < lo[k] || from[k] > hi[k]) return 0;
            continue;
        }
        float a = (lo[k] - from[k]) / d[k], b = (hi[k] - from[k]) / d[k];
        float next = fminf(a, b);
        if (next > enter) {
            enter = next;
            axis = k;
        }
        leave = fminf(leave, fmaxf(a, b));
        if (fmaxf(enter, 0.0f) > leave) return 0;
    }
    if (distance) *distance = fmaxf(enter, 0.0f);
    if (normal) {
        normal[0] = normal[1] = normal[2] = 0.0f;
        if (axis >= 0) normal[axis] = d[axis] > 0.0f ? -1.0f : 1.0f;
    }
    return 1;
}

static int mesh_segment(const mesh *ms, const float from[3], const float to[3], float *nearest,
                        float normal[3], int geometry_normal)
{
    float d[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
    if (!box_segment(ms->min, ms->max, from, d, *nearest, NULL, NULL)) return 0;
    int hit = 0;
    for (int j = 0; j < ms->npolys; j++) {
        const mesh_poly *pq = &ms->p[j];
        for (int k = 1; k + 1 < pq->n; k++) {
            const wtb_vertex *a = &ms->v[pq->idx[0]], *b = &ms->v[pq->idx[k]], *c = &ms->v[pq->idx[k + 1]];
            float va[3] = {a->x, a->y, a->z}, vb[3] = {b->x, b->y, b->z}, vc[3] = {c->x, c->y, c->z}, at;
            if (!ray_tri(from, d, va, vb, vc, &at) || at >= *nearest) continue;
            *nearest = at;
            hit = 1;
            if (!normal) continue;
            normal[0] = pq->nx; normal[1] = pq->ny; normal[2] = pq->nz;
            if (geometry_normal) {
                float ab[3] = {vb[0] - va[0], vb[1] - va[1], vb[2] - va[2]};
                float ac[3] = {vc[0] - va[0], vc[1] - va[1], vc[2] - va[2]};
                normal[0] = ab[1] * ac[2] - ab[2] * ac[1];
                normal[1] = ab[2] * ac[0] - ab[0] * ac[2];
                normal[2] = ab[0] * ac[1] - ab[1] * ac[0];
                float l = sqrtf(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
                if (l > 0.0f) for (int axis = 0; axis < 3; axis++) normal[axis] /= l;
            }
        }
    }
    return hit;
}

static void model_point(const instance *in, const float p[3], float out[3])
{
    float dx = p[0] - in->x, dy = p[1] - in->y, dz = p[2] - in->z;
    if (in->has_m) {
        for (int k = 0; k < 3; k++) out[k] = in->m[k] * dx + in->m[3 + k] * dy + in->m[6 + k] * dz;
    } else {
        out[0] = dx * in->rc - dz * in->rs;
        out[1] = dy;
        out[2] = dx * in->rs + dz * in->rc;
    }
}

int world_model_segment(const world *w, int id, const float from[3], const float to[3], float *nearest)
{
    if (id < 0 || id >= w->ninst || w->inst[id].mesh < 0) return 0;
    return mesh_segment(&w->meshes[w->inst[id].mesh], from, to, nearest, NULL, 0);
}

int world_object_segment(const world *w, int id, const float from[3], const float to[3], float *nearest)
{
    if (id < 0 || id >= w->ninst) return 0;
    const instance *in = &w->inst[id];
    if (in->hidden || in->fx || in->mesh < 0) return 0;
    float a[3], b[3];
    model_point(in, from, a);
    model_point(in, to, b);
    return mesh_segment(&w->meshes[in->mesh], a, b, nearest, NULL, 0);
}

int world_ground_segment(const world *w, const float from[3], const float to[3], float *nearest)
{
    int hit = 0;
    for (int i = 0; i < w->nground; i++)
        hit |= world_object_segment(w, i, from, to, nearest);
    return hit;
}

static int world_trace(const world *w, const float p0[3], const float p1[3], float *t, float normal[3], int motion)
{
    int best = -1;
    float bt = 2, bn[3] = {0, 1, 0};
    const float segment[3] = {p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]};
    const float l2 = segment[0] * segment[0] + segment[1] * segment[1] + segment[2] * segment[2];
    for (int i = 0; i < w->ninst; i++) {
        const instance *in = &w->inst[i];
        if (!(motion ? in->motion_shape : in->solid) || in->hidden || in->fx || in->mesh < 0) continue;
        const mesh *ms = &w->meshes[in->mesh];
        /* A quick reject on the model's reach about its origin. */
        float u = l2 > 0.0f ? ((in->x - p0[0]) * segment[0] + (in->y - p0[1]) * segment[1] +
                               (in->z - p0[2]) * segment[2]) / l2 : 0.0f;
        u = fmaxf(0.0f, fminf(u, 1.0f));
        float dx = p0[0] + segment[0] * u - in->x, dy = p0[1] + segment[1] * u - in->y;
        float dz = p0[2] + segment[2] * u - in->z;
        if (dx * dx + dy * dy + dz * dz > ms->ray_extent2) continue;
        /* Kind 0 and 1 movements use the posed world box (0x10023199 -> 0x10021d83). */
        if (motion && in->motion_shape == MOTION_BOX) {
            float lo[3], hi[3], at, n[3];
            object_world_bounds(in, ms, lo, hi);
            if (box_segment(lo, hi, p0, segment, bt, &at, normal ? n : NULL) && at < bt) {
                best = i;
                bt = at;
                if (normal) memcpy(bn, n, sizeof bn);
            }
            continue;
        }
        float a[3], b[3], n[3];
        model_point(in, p0, a);
        model_point(in, p1, b);
        if (!mesh_segment(ms, a, b, &bt, normal ? n : NULL, motion)) continue;
        best = i;
        if (normal) {
            if (in->has_m) {
                for (int k = 0; k < 3; k++)
                    bn[k] = in->m[3 * k] * n[0] + in->m[3 * k + 1] * n[1] + in->m[3 * k + 2] * n[2];
            } else {
                bn[0] = in->rc * n[0] + in->rs * n[2];
                bn[1] = n[1];
                bn[2] = in->rc * n[2] - in->rs * n[0];
            }
        }
    }
    if (best >= 0) { *t = bt; if (normal) memcpy(normal, bn, sizeof bn); }
    return best;
}

int world_ray(const world *w, const float p0[3], const float p1[3], float *t)
{
    return world_trace(w, p0, p1, t, NULL, 0);
}

int world_ray_n(const world *w, const float p0[3], const float p1[3], float *t, float *ny)
{
    float normal[3];
    int hit = world_trace(w, p0, p1, t, ny ? normal : NULL, 0);
    if (hit >= 0 && ny) *ny = normal[1];
    return hit;
}

int world_motion_ray(const world *w, const float p0[3], const float p1[3], float *t, float normal[3])
{
    return world_trace(w, p0, p1, t, normal, 1);
}

int world_object_pose(const world *w, int id, float *x, float *y, float *z, float *s, float *c)
{
    if (id < 0 || id >= w->ninst) return -1;
    const instance *in = &w->inst[id];
    *x = in->x; *y = in->y; *z = in->z; *s = in->rs; *c = in->rc;
    return in->hidden;
}

int world_project_depth(const camera *cam, int w, int h, float x, float y, float z, float *sx, float *sy,
                        float *depth)
{
    float f = world_focal(cam, h);
    float cy = cosf(cam->yaw * PI_F / 180), syw = sinf(cam->yaw * PI_F / 180);
    float cp = cosf(cam->pitch * PI_F / 180), sp = sinf(cam->pitch * PI_F / 180);
    float px = x - cam->x, py = y - cam->y, pz = z - cam->z;
    float x1 = px * cy - pz * syw, z1 = px * syw + pz * cy;
    float y2 = py * cp - z1 * sp, z2 = py * sp + z1 * cp;
    world_view_roll(cam, &x1, &y2);
    if (depth) *depth = z2;
    *sx = (float)w * 0.5f + x1 * f / (z2 > 1e-3f ? z2 : 1e-3f);
    *sy = (float)h * 0.5f - y2 * f / (z2 > 1e-3f ? z2 : 1e-3f);
    if (z2 <= 1.0f) {   /* behind: push it off screen on its side */
        *sx = x1 >= 0 ? (float)w * 4 : -(float)w * 3;
        *sy = (float)h * 0.5f;
        return 0;
    }
    return *sx >= 0 && *sy >= 0 && *sx < (float)w && *sy < (float)h;
}

void world_set_dynamic_lights(world *w, int on)
{
    if (!w) return;
    w->dyn_lights = on != 0;
    if (!on) w->nflash = 0;
}

int world_add_light(world *w, float x, float y, float z, int life)
{
    /* 0x1004b275: none with 0x10118194 off; 0x1004b03d takes a free record (the list's tail), age 0; 0x1004b2e1(slot,
     * 0xf, ...): the position, type 1, radius 20000.0 (0x469c4000), the life; 0x1004b7a6: on */
    if (!w || !w->dyn_lights || w->nlight >= WORLD_LIGHTS) return -1;
    int k = 0;
    while (k < WORLD_LIGHTS && w->light[k].on) k++;
    if (k == WORLD_LIGHTS) return -1;
    w->light[k].on = 1;
    w->light[k].x = x; w->light[k].y = y; w->light[k].z = z;
    w->light[k].radius = 20000.0f;
    w->light[k].life = life;
    w->light[k].age = 0;
    w->light_order[w->nlight++] = k;
    return k;
}

void world_muzzle_flash(world *w, const float at[3], int ticks)
{
    if (!w || !w->dyn_lights || ticks <= 0 || w->nflash >= WORLD_FLASHES) return;
    int i = w->nflash++;
    w->flashes[i].x = at[0];
    w->flashes[i].y = at[1];
    w->flashes[i].z = at[2];
    w->flashes[i].ticks = w->flashes[i].life = ticks;
}

void world_lights_tick(world *w, int ticks)
{
    /* 0x1004b193, once a frame: each light whose life isn't -1 ages by the frame's ticks (0x10130770); past its life
     * it goes back to the pool (0x1004b2b3 -> 0x1004afd2) */
    if (!w) return;
    for (int i = w->nflash - 1; i >= 0; i--)
        if ((w->flashes[i].ticks -= ticks) <= 0) w->flashes[i] = w->flashes[--w->nflash];
    int n = 0;
    for (int i = 0; i < w->nlight; i++) {
        int k = w->light_order[i];
        if (w->light[k].life != -1 && w->light[k].life < (w->light[k].age += ticks)) { w->light[k].on = 0; continue; }
        w->light_order[n++] = k;
    }
    w->nlight = n;
}

void world_set_coloured_light(world *w, int on)
{
    if (w) w->d3d_grey = !on;
}

void world_draw_wireframe(world *w, raster_target *t, const camera *cam, const int *ids, const unsigned char *colour, int n)
{
    float cy = cosf(cam->yaw * PI_F / 180), sy = sinf(cam->yaw * PI_F / 180);
    float cp = cosf(cam->pitch * PI_F / 180), sp = sinf(cam->pitch * PI_F / 180);
    float f = world_focal(cam, t->h);
    g_near = w->near_z > 0 ? w->near_z : NEAR_640;
    /* Draw through scenery without disturbing the main depth buffer. */
    for (int i = 0; i < n; i++) {
        if (ids[i] < 0 || ids[i] >= w->ninst) continue;
        const instance *in = &w->inst[ids[i]];
        if (in->hidden || in->mesh < 0) continue;
        const uint8_t *pc = w->pal[colour[i]];
        uint32_t argb = 0xff000000u | ((uint32_t)pc[0] << 16) | ((uint32_t)pc[1] << 8) | pc[2];
        if (!w->software && w->infrared) argb = infrared_color(argb);
        const mesh *ms = &w->meshes[in->mesh];
        vview *vv = malloc((size_t)ms->nverts * sizeof *vv);
        if (!vv) continue;
        for (int j = 0; j < ms->nverts; j++) {
            const wtb_vertex *v = &ms->v[j];
            float wx, wy, wz;
            if (in->has_m) {
                wx = in->m[0] * v->x + in->m[1] * v->y + in->m[2] * v->z + in->x;
                wy = in->m[3] * v->x + in->m[4] * v->y + in->m[5] * v->z + in->y;
                wz = in->m[6] * v->x + in->m[7] * v->y + in->m[8] * v->z + in->z;
            } else {
                wx = v->x * in->rc + v->z * in->rs + in->x;
                wz = -v->x * in->rs + v->z * in->rc + in->z;
                wy = v->y + in->y;
            }
            float px = wx - cam->x, py = wy - cam->y, pz = wz - cam->z;
            float x1 = px * cy - pz * sy, z1 = px * sy + pz * cy;
            memset(&vv[j], 0, sizeof vv[j]);
            vv[j].x = x1; vv[j].y = py * cp - z1 * sp; vv[j].z = py * sp + z1 * cp;
            world_view_roll(cam, &vv[j].x, &vv[j].y);
            vv[j].lr = vv[j].lg = vv[j].lb = vv[j].f = 1.0f;
        }
        for (int j = 0; j < ms->npolys; j++) {
            const mesh_poly *q = &ms->p[j];
            vview pin[WTB_MAX_POLY], pout[WTB_MAX_POLY * 2];
            for (int k = 0; k < q->n; k++) pin[k] = vv[q->idx[k]];
            int m = clip_near(pin, q->n, pout);
            if (m < 3) continue;
            float points[WTB_MAX_POLY * 2][2];
            for (int k = 0; k < m; k++) {
                float scale = f / pout[k].z;
                points[k][0] = t->w * 0.5f + pout[k].x * scale;
                points[k][1] = t->h * 0.5f - pout[k].y * scale;
            }
            for (int k = 0; k < m; k++)
                outline_edge(t, points[k], points[(k + 1) % m], argb);
        }
        free(vv);
    }
}

void world_set_near(world *w, float near_z)
{
    w->near_z = near_z;
}

void world_set_close(world *w, int id, int on)
{
    if (id >= 0 && id < w->ninst) w->inst[id].close = on;
}
