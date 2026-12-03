#include "modelview.h"
#include "raster_gpu.h"

#include "gearmodel.h"
#include "material.h"
#include "raster.h"
#include "shell_picture.h"
#include "shell_tables.h"
#include "tex.h"
#include "wtb.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { char name[40]; int ok; uint32_t *px; uint8_t *xel; raster_texture rt, xrt; } mv_tex;

typedef struct {
    int      n;
    uint16_t idx[WTB_MAX_POLY];
    int      tex;
    uint32_t color;
} mv_poly;

typedef struct {
    char        name[11];
    int         ok;
    int         nverts, npolys;
    wtb_vertex *v;
    mv_poly    *p;
} mv_mesh;

struct modelview {
    hg_archive  *a;
    material_set mat;
    int          mat_loaded;
    mv_tex      *tex;   int ntex;
    mv_mesh     *mesh;  int nmesh;
    gearmodel    gm;
    int          has;
    int          part_mesh[GEARMODEL_MAX];
    float        scene_matrix[GEARMODEL_MAX][9];
    float        scene_eye[3], scene_angle[3], scene_pivot[3];
    int          briefing;
    char         gear[32];
    float        mn[3], mx[3];
    uint8_t     *luma;      /* FOG.TBL (32 x 256), NULL if absent */
    int          luma_tried;
    int          ambient;   /* the light's +0x2a: 45 (FUN_1008f502 draws a gear over the game's level with 5) */
    uint8_t      marked[96];
    raster_target rt;
    SDL_Renderer *renderer;
    raster_gpu *gpu;
    raster_gpu_view view;
    /* the last drawing's view (for modelview_screen / modelview_pick) */
    int          drawn, vx0, vy0, vw, vh;
    float        place[3], turn;
    int          clip, cx0, cy0, cx1, cy1;   /* modelview_clip: the screen rectangle drawn into */
};

modelview *modelview_open(hg_archive *a)
{
    modelview *v = calloc(1, sizeof *v);
    if (v) { v->a = a; v->ambient = 45; }
    return v;
}

void modelview_close(modelview *v)
{
    if (!v) return;
    for (int i = 0; i < v->ntex; i++) { free(v->tex[i].px); free(v->tex[i].xel); }
    free(v->luma);
    free(v->tex);
    for (int i = 0; i < v->nmesh; i++) { free(v->mesh[i].v); free(v->mesh[i].p); }
    free(v->mesh);
    if (v->mat_loaded) material_free(&v->mat);
    if (v->gpu) raster_gpu_free_view(v->gpu, &v->view);
    raster_gpu_destroy(v->gpu);
    raster_free(&v->rt);
    free(v);
}

void modelview_renderer(modelview *v, SDL_Renderer *renderer)
{
    if (v && renderer && !strcmp(SDL_GetRendererName(renderer), "gpu")) {
        v->renderer = renderer;
        v->gpu = raster_gpu_create(renderer);
        if (!v->gpu) fprintf(stderr, "Could not initialize GPU model preview: %s\n", SDL_GetError());
    }
}

/* 0x1012b93c: the shell's tables, loaded once */
static void load_materials(modelview *v)
{
    if (v->mat_loaded) return;
    v->mat_loaded = 1;
    for (int i = 0; i < SHELL_TLTS; i++) material_load(&v->mat, v->a, shell_tlt[i], "TLT");
    for (int i = 0; i < SHELL_MLTS; i++) material_load(&v->mat, v->a, shell_mlt[i], "MLT");
}

static int load_tex(modelview *v, const char *name)
{
    for (int i = 0; i < v->ntex; i++) if (!strcmp(v->tex[i].name, name)) return v->tex[i].ok ? i : -1;
    mv_tex *nt = realloc(v->tex, (size_t)(v->ntex + 1) * sizeof *nt);
    if (!nt) return -1;
    v->tex = nt;
    mv_tex *e = &v->tex[v->ntex++];
    memset(e, 0, sizeof *e);
    snprintf(e->name, sizeof e->name, "%s", name);
    size_t len;
    uint8_t *d = hga_load(v->a, name, "TEX", &len, NULL);
    hg_texture t;
    if (d && !tex_parse_tex(d, len, &t)) {
        e->px = malloc((size_t)t.w * t.h * 4);
        if (e->px) {
            for (int i = 0; i < t.w * t.h; i++) {
                const uint8_t *p = t.pal[t.idx[i]];
                uint32_t al = t.type == 0 ? 255u : 255u - p[3];
                e->px[i] = (al << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0];
            }
            e->rt.w = t.w; e->rt.h = t.h; e->rt.texels = e->px;
            e->ok = 1;
        }
        tex_free(&t);
    }
    free(d);
    /* the software renderer's texels: the XEL of the same name, at its own size (GATOETOP's is 64 x 64, its TEX 32 x 32) */
    size_t xl;
    uint8_t *xd = hga_load(v->a, name, "XEL", &xl, NULL);
    hg_texture x;
    if (xd && !tex_parse_xel(xd, xl, &x)) {
        e->xel = x.idx;
        e->xrt.w = x.w; e->xrt.h = x.h; e->xrt.idx = e->xel;
        e->ok = 1;
    }
    free(xd);
    return e->ok ? v->ntex - 1 : -1;
}

static int load_mesh(modelview *v, const char *name)
{
    for (int i = 0; i < v->nmesh; i++) if (!strcmp(v->mesh[i].name, name)) return v->mesh[i].ok ? i : -1;
    mv_mesh *nm = realloc(v->mesh, (size_t)(v->nmesh + 1) * sizeof *nm);
    if (!nm) return -1;
    v->mesh = nm;
    mv_mesh *ms = &v->mesh[v->nmesh++];
    memset(ms, 0, sizeof *ms);
    snprintf(ms->name, sizeof ms->name, "%s", name);
    size_t len;
    uint8_t *d = hga_load(v->a, name, "WTB", &len, NULL);
    wtb_model m;
    if (!d || wtb_parse(d, len, &m)) { free(d); return -1; }
    free(d);
    int nv = 0, np = 0;
    for (int i = 0; i < m.count; i++) { nv += m.obj[i].nverts; np += m.obj[i].npolys; }
    ms->v = malloc((size_t)(nv ? nv : 1) * sizeof *ms->v);
    ms->p = malloc((size_t)(np ? np : 1) * sizeof *ms->p);
    if (!ms->v || !ms->p) { wtb_free(&m); return -1; }
    int vb = 0;
    for (int i = 0; i < m.count; i++) {
        const wtb_object *o = &m.obj[i];
        for (int j = 0; j < o->nverts; j++) ms->v[ms->nverts++] = o->v[j];
        for (int j = 0; j < o->npolys; j++) {
            const wtb_poly *g = &o->p[j];
            mv_poly *q = &ms->p[ms->npolys++];
            q->n = g->n;
            for (int k = 0; k < g->n; k++) q->idx[k] = (uint16_t)(g->idx[k] + vb);
            q->tex = -1;
            q->color = 0xff808080u;
            const tlt_entry *te = o->legacy ? NULL : material_find_label(&v->mat, g->label);
            const mlt_entry *me = te ? material_find_texture(&v->mat, te->texture) : NULL;
            if (me) {
                q->color = 0xff000000u | ((uint32_t)me->rgb[0] << 16) | ((uint32_t)me->rgb[1] << 8) | me->rgb[2];
                if (me->type != 0 && me->type != 1 && me->type != 4) {
                    char t[40];
                    if (me->type == 3) snprintf(t, sizeof t, "%s%s%u", me->name, me->p4c < 10 ? "0" : "", me->p4c);
                    else snprintf(t, sizeof t, "%s", me->name);
                    q->tex = load_tex(v, t);
                }
            }
        }
        vb += o->nverts;
    }
    wtb_free(&m);
    ms->ok = 1;
    return v->nmesh - 1;
}

static int setup(modelview *v)
{
    load_materials(v);
    for (int k = 0; k < 3; k++) { v->mn[k] = 1e30f; v->mx[k] = -1e30f; }
    for (int i = 0; i < v->gm.nparts; i++) {
        int m = v->part_mesh[i] = load_mesh(v, v->gm.part[i].model0);
        if (m < 0) continue;
        const mv_mesh *ms = &v->mesh[m];
        const float o[3] = {v->gm.part[i].x, v->gm.part[i].y, v->gm.part[i].z};
        for (int j = 0; j < ms->nverts; j++) {
            const float p[3] = {ms->v[j].x + o[0], ms->v[j].y + o[1], ms->v[j].z + o[2]};
            for (int k = 0; k < 3; k++) { if (p[k] < v->mn[k]) v->mn[k] = p[k]; if (p[k] > v->mx[k]) v->mx[k] = p[k]; }
        }
    }
    v->has = v->mn[0] <= v->mx[0];
    return v->has ? 0 : -1;
}

int modelview_set_gear(modelview *v, const char *gdf)
{
    v->briefing = 0;
    if (!gdf || !gdf[0]) { v->has = 0; v->gear[0] = 0; return -1; }
    if (v->has && !strcmp(v->gear, gdf)) return 0;
    snprintf(v->gear, sizeof v->gear, "%s", gdf);
    v->has = 0;
    if (gearmodel_load(v->a, gdf, &v->gm)) return -1;
    return setup(v);
}

int modelview_set_data(modelview *v, const uint8_t *d, size_t len, const char (*extra)[9])
{
    v->briefing = 0;
    v->gear[0] = 0;
    v->has = 0;
    if (gearmodel_parse(d, len, &v->gm)) return -1;
    for (int r = 0; extra && r < v->gm.nrec && r < 96; r++) {
        if (!extra[r][0] || v->gm.nparts >= GEARMODEL_MAX) continue;
        gearmodel_part *q = &v->gm.part[v->gm.nparts++];
        memset(q, 0, sizeof *q);
        snprintf(q->model, sizeof q->model, "%s", extra[r]);
        snprintf(q->model0, sizeof q->model0, "%s", extra[r]);
        q->x = v->gm.rec[r][0]; q->y = v->gm.rec[r][1]; q->z = v->gm.rec[r][2];
        q->rec = r;
    }
    return setup(v);
}

int modelview_set_parts(modelview *v, const char (*model)[9], const float (*pos)[3], int n)
{
    v->briefing = 0;
    v->gear[0] = 0;
    v->has = 0;
    memset(&v->gm, 0, sizeof v->gm);
    for (int i = 0; i < n && i < GEARMODEL_MAX; i++) {
        gearmodel_part *q = &v->gm.part[v->gm.nparts++];
        snprintf(q->model, sizeof q->model, "%s", model[i]);
        snprintf(q->model0, sizeof q->model0, "%s", model[i]);
        q->x = pos[i][0]; q->y = pos[i][1]; q->z = pos[i][2];
        q->rec = -1;
        q->parent = -1;
    }
    return setup(v);
}

static void prop_matrix(float m[9], const brf_prop *p)
{
    const float rad = 3.14159265f / 180.0f;
    float sx = sinf(p->angle[0] * rad), cx = cosf(p->angle[0] * rad);
    float sy = sinf(p->angle[1] * rad), cy = cosf(p->angle[1] * rad);
    float sz = sinf(p->angle[2] * rad), cz = cosf(p->angle[2] * rad);
    const float r[9] = {
        cy * cz, sx * sy * cz - cx * sz, cx * sy * cz + sx * sz,
        cy * sz, sx * sy * sz + cx * cz, cx * sy * sz - sx * cz,
        -sy,     sx * cy,                cx * cy
    };
    for (int i = 0; i < 9; i++) m[i] = r[i] * p->scale[i % 3];
}

int modelview_set_briefing(modelview *v, const brf_scene *scene)
{
    v->gear[0] = 0;
    v->briefing = 1;
    memset(&v->gm, 0, sizeof v->gm);
    memcpy(v->scene_eye, scene->eye, sizeof v->scene_eye);
    memcpy(v->scene_angle, scene->angle, sizeof v->scene_angle);
    for (int i = 0; i < scene->nprops && i < GEARMODEL_MAX; i++) {
        const brf_prop *p = &scene->prop[i];
        gearmodel_part *q = &v->gm.part[v->gm.nparts++];
        snprintf(q->model0, sizeof q->model0, "%s", p->model);
        q->x = p->position[0]; q->y = p->position[1]; q->z = p->position[2];
        q->rec = q->parent = -1;
        prop_matrix(v->scene_matrix[i], p);
    }
    if (setup(v)) return -1;
    /* The shell uses the bounding box of the loaded prop origins (0x100729a4). */
    float lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
    for (int i = 0; i < v->gm.nparts; i++) {
        if (v->part_mesh[i] < 0) continue;
        const float *p = scene->prop[i].position;
        for (int k = 0; k < 3; k++) { lo[k] = fminf(p[k], lo[k]); hi[k] = fmaxf(p[k], hi[k]); }
    }
    for (int k = 0; k < 3; k++) v->scene_pivot[k] = lo[k] * 0.5f + hi[k] * 0.5f;
    return 0;
}

void modelview_offset_briefing(modelview *v, const float eye[3], const float angle[3])
{
    for (int i = 0; i < 3; i++) {
        v->scene_eye[i] += eye[i];
        v->scene_angle[i] += angle[i];
    }
}

/* The camera (traced): the shell's camera (0x10204500) sits at the origin looking along +z, unturned; its zoom
 * (+0x18) is 1.0 and its aspect (+0x44) 480 x 4/3 / 640 = 1.0 (0x10178ff3). Projection (0x10056736, set up per
 * drawing by 0x100c4a40 from the view's rectangle): centre ((x0 + 1 + x1) >> 1, (y0 + 1 + y1) >> 1), focal length
 * ((x1 - x0 + 1) >> 1) x zoom on both axes (x aspect), y up; near = half width x 0.5 + 1.
 * The object (the design's root, 0x1011b5fd): turned 180 degrees about y (it faces the camera), then by the arrow
 * keys; placed at the root item's view place (place[]). Its quaternion becomes the matrix of 0x1003d83f, applied
 * as M v + t (0x1003c8d0): for a turn a about y, x' = x cos a + z sin a, z' = z cos a - x sin a. */
typedef struct {
    float ca, sa, px, py, pz, cx, cy, f, nearz;
    int briefing;
    float pivot[3], cp, sp, ch, sh, cr, sr;
} mv_xf;

static void xf_setup(const modelview *v, mv_xf *t)
{
    float a = v->turn * 3.14159265f / 180;
    t->ca = cosf(a); t->sa = sinf(a);
    t->px = v->place[0]; t->py = v->place[1]; t->pz = v->place[2];
    int x0 = v->vx0, y0 = v->vy0, x1 = v->vx0 + v->vw - 1, y1 = v->vy0 + v->vh - 1;
    int hw = (x1 - x0 + 1) >> 1;
    if (hw < 2) hw = 1;
    t->cx = (float)(((x0 + 1 + x1) >> 1) - x0);   /* in the view's own pixels */
    t->cy = (float)(((y0 + 1 + y1) >> 1) - y0);
    t->f = (float)hw * 1.0f;
    t->nearz = (float)hw * 0.5f + 1.0f;
    t->briefing = v->briefing;
    if (t->briefing) {
        memcpy(t->pivot, v->scene_pivot, sizeof t->pivot);
        t->px = t->pivot[0] - v->scene_eye[0];
        t->py = t->pivot[1] - v->scene_eye[1];
        t->pz = t->pivot[2] - v->scene_eye[2];
        const float rad = 3.14159265f / 180.0f;
        float p = -v->scene_angle[0] * rad, h = v->scene_angle[1] * rad, r = v->scene_angle[2] * rad;
        t->cp = cosf(p); t->sp = sinf(p); t->ch = cosf(h); t->sh = sinf(h);
        t->cr = cosf(r); t->sr = sinf(r);
    }
}

/* a point of the model (from its root) to the camera */
static void xf_point(const mv_xf *t, float x, float y, float z, float out[3])
{
    if (t->briefing) { x -= t->pivot[0]; y -= t->pivot[1]; z -= t->pivot[2]; }
    out[0] = x * t->ca + z * t->sa + t->px;
    out[1] = y + t->py;
    out[2] = z * t->ca - x * t->sa + t->pz;
    if (t->briefing) {
        float side = out[0] * t->ch - out[2] * t->sh;
        float forward = out[0] * t->sh + out[2] * t->ch;
        float up = out[1] * t->cp - forward * t->sp;
        out[2] = out[1] * t->sp + forward * t->cp;
        out[0] = side * t->cr + up * t->sr;
        out[1] = up * t->cr - side * t->sr;
    }
}

/* SOFTWARE look's luma for a vertex (the shell's lighting, 0x1003ba56 with the camera's light from the shell's set-up,
 * 0x1012b1e8: a point light (+0x28 = 0) at (0, 10000, -3000), ambient (+0x2a) 45, intensity 128 (0x1020438c)).
 * Per object (each part is one, 0x1003b3ca): the light's offset from the object's place, light - t, NOT turned into
 * the object's frame (0x1003ba56 with +0x28 = 0; only a directional light, +0x28 = 1, is turned), against the
 * object's own vertices and normals - so the light turns with the model. i = clamp(dot(normal, rel - vertex) /
 * |rel - vertex| x 128, -127, 127); L = 45 + i x 128 / 128 when that is > 0, clamped to 128; row = L x 255 >> 10 (a
 * textured polygon's draw word, 0x10039900), clamped to 4..31. The shell hands the renderer row << 3 (0x10035fff's
 * caller, software: no | 7) and the table upside down (0x10035fff), so the TBL row is 31 - (1 - (row << 3) / 255) x
 * 31, as world.c. Returns that index; *light the L for the true-colour look. */
static float vertex_luma(const float rel[3], const wtb_vertex *v, float *light, int ambient)
{
    float lx = rel[0] - v->x, ly = rel[1] - v->y, lz = rel[2] - v->z;
    /* the length (0x1003e364): the largest of |x|, |y|, |z| plus a quarter of the other two */
    float ax = fabsf(lx), ay = fabsf(ly), az = fabsf(lz), big = ax, o1 = az, o2 = ay;
    if (ax < az) { big = az; o1 = ax; }
    if (big < ay) { float b0 = big; big = ay; o2 = b0; }
    float len = (big * 4.0f + o1 + o2) / 4.0f;
    int L = ambient;
    if (ax < 1e-7f && ay < 1e-7f && az < 1e-7f) L += 0x7f;   /* at the light: 0x7f (0x100480ac) */
    else if (len > 0) {
        int i = (int)((v->nx * lx + v->ny * ly + v->nz * lz) / len * 128.0f);
        if (i > 127) i = 127;
        if (i < -127) i = -127;
        int li = (int)((float)(i * 128) / 128.0f);
        if (li > 0) L += li;
    }
    if (L > 0x80) L = 0x80;
    int row = L * 255 >> 10;
    if (row < 4) row = 4;
    if (row > 31) row = 31;
    *light = (float)L / 128.0f;
    float f = (float)(row << 3) / 255.0f;
    return (1.0f - f) * 31.0f;
}

static void load_luma(modelview *v)
{
    if (v->luma_tried) return;
    v->luma_tried = 1;
    size_t len;
    uint8_t *d = hga_load(v->a, "FOG", "TBL", &len, NULL);   /* the shell's luma table (0x1012b1e8 -> 0x10035fff) */
    if (d && len >= 32 * 256) v->luma = d; else free(d);
}

void modelview_clip(modelview *v, int on, int x0, int y0, int x1, int y1)
{
    v->clip = on; v->cx0 = x0; v->cy0 = y0; v->cx1 = x1; v->cy1 = y1;
}

void modelview_set_ambient(modelview *v, int ambient)
{
    if (v) v->ambient = ambient;
}

void modelview_mark(modelview *v, const uint8_t marked[96])
{
    memcpy(v->marked, marked, sizeof v->marked);
}

static void mark_edge(raster_target *r, const raster_vertex *a, const raster_vertex *b)
{
    if (r->ops) {
        raster_vertex aa = *a, bb = *b;
        aa.iw *= 1.005f; bb.iw *= 1.005f;
        raster_gpu_line(r, &aa, &bb, 1.0f, 0xff00fc00u, 0);
        return;
    }
    const float start[2] = {a->x, a->y}, delta[2] = {b->x - a->x, b->y - a->y};
    const int limit[2] = {r->w - 1, r->h - 1};
    float lo = 0, hi = 1;
    for (int axis = 0; axis < 2; axis++) {
        if (!isfinite(start[axis]) || !isfinite(delta[axis])) return;
        if (!delta[axis]) {
            if (start[axis] < 0 || start[axis] > limit[axis]) return;
        } else {
            float first = -start[axis] / delta[axis], last = (limit[axis] - start[axis]) / delta[axis];
            lo = fmaxf(lo, fminf(first, last));
            hi = fminf(hi, fmaxf(first, last));
        }
    }
    if (hi < lo) return;
    int max_steps = r->w > r->h ? r->w : r->h;
    float span = fmaxf(fabsf(delta[0]), fabsf(delta[1])) * (hi - lo);
    int steps = (int)fmaxf(1, fminf((float)max_steps, ceilf(span)));
    for (int i = 0; i <= steps; i++) {
        float t = lo + (hi - lo) * ((float)i / (float)steps);
        float sx = roundf(a->x + t * delta[0]), sy = roundf(a->y + t * delta[1]);
        if (!(sx >= 0 && sx < r->w && sy >= 0 && sy < r->h)) continue;
        int x = (int)sx, y = (int)sy;
        size_t pixel = (size_t)y * r->w + x;
        float depth = a->iw + t * (b->iw - a->iw);
        if (depth * 1.005f < r->depth[pixel]) continue;
        r->color[pixel] = 0xff00fc00u;
        r->depth[pixel] = fmaxf(r->depth[pixel], depth);
    }
}

typedef struct {
    float x, y, z;
    float u, v, light, lum;
} model_vertex;

static int clip_model_near(const model_vertex *in, int n, float near, model_vertex *out)
{
    int count = 0;
    for (int i = 0; i < n; i++) {
        const model_vertex *a = &in[i], *b = &in[(i + 1) % n];
        int a_seen = a->z >= near, b_seen = b->z >= near;
        if (a_seen) out[count++] = *a;
        if (a_seen == b_seen) continue;
        float t = (near - a->z) / (b->z - a->z);
        out[count++] = (model_vertex){
            a->x + t * (b->x - a->x), a->y + t * (b->y - a->y), near,
            a->u + t * (b->u - a->u), a->v + t * (b->v - a->v),
            a->light + t * (b->light - a->light), a->lum + t * (b->lum - a->lum)
        };
    }
    return count;
}

void modelview_draw(modelview *v, uint32_t *out, const uint8_t (*pal)[3], int x0, int y0, int x1, int y1,
                    const float place[3], float turn)
{
    if (!v->has || x1 <= x0 || y1 <= y0) return;
    int w = x1 - x0 + 1, h = y1 - y0 + 1;
    if (v->rt.w != w || v->rt.h != h) {
        raster_free(&v->rt);
        if (v->gpu) {
            raster_gpu_free_view(v->gpu, &v->view);
            if (!raster_gpu_make_view(v->gpu, &v->view, &v->rt, w, h)) return;
        } else if (raster_init(&v->rt, w, h)) return;
    }
    if (v->gpu) raster_gpu_begin(v->gpu);
    raster_clear(&v->rt, 0);
    load_luma(v);
    int sw = pal && v->luma;
    v->rt.pal = sw ? pal : NULL;
    v->rt.luma = sw ? v->luma : NULL;
    v->rt.bilinear = !sw;
    v->drawn = 1; v->vx0 = x0; v->vy0 = y0; v->vw = w; v->vh = h; v->turn = turn;
    for (int k = 0; k < 3; k++) v->place[k] = place[k];
    mv_xf t;
    xf_setup(v, &t);
    for (int i = 0; i < v->gm.nparts; i++) {
        int mi = v->part_mesh[i];
        if (mi < 0) continue;
        const mv_mesh *ms = &v->mesh[mi];
        const gearmodel_part *pt = &v->gm.part[i];
        /* the part's object: its place, and the light's offset from it (vertex_luma) */
        float tp[3], rel[3];
        xf_point(&t, pt->x, pt->y, pt->z, tp);
        rel[0] = 0.0f - tp[0]; rel[1] = 10000.0f - tp[1]; rel[2] = -3000.0f - tp[2];
        for (int j = 0; j < ms->npolys; j++) {
            const mv_poly *q = &ms->p[j];
            model_vertex vertices[WTB_MAX_POLY], clipped[WTB_MAX_POLY * 2];
            const model_vertex *front = vertices;
            int behind = 0;
            int ok = 1;
            for (int k = 0; k < q->n && ok; k++) {
                const wtb_vertex *mv = &ms->v[q->idx[k]];
                float c[3];
                float x = mv->x, y = mv->y, z = mv->z;
                if (v->briefing) {
                    const float *m = v->scene_matrix[i];
                    x = m[0] * mv->x + m[1] * mv->y + m[2] * mv->z;
                    y = m[3] * mv->x + m[4] * mv->y + m[5] * mv->z;
                    z = m[6] * mv->x + m[7] * mv->y + m[8] * mv->z;
                }
                xf_point(&t, x + pt->x, y + pt->y, z + pt->z, c);
                if (!isfinite(c[0]) || !isfinite(c[1]) || !isfinite(c[2])) { ok = 0; break; }
                behind += c[2] < t.nearz;
                float lit;
                float lum = vertex_luma(rel, mv, &lit, v->ambient);
                vertices[k] = (model_vertex){c[0], c[1], c[2], mv->u, mv->v, lit, lum};
            }
            if (!ok || behind == q->n) continue;
            int n = q->n;
            if (behind) {
                n = clip_model_near(vertices, n, t.nearz, clipped);
                front = clipped;
            }
            raster_vertex rv[WTB_MAX_POLY * 2];
            for (int k = 0; k < n; k++) {
                const model_vertex *p = &front[k];
                float iz = 1.0f / p->z;
                rv[k] = (raster_vertex){
                    .x = t.cx + p->x * t.f * iz, .y = t.cy - p->y * t.f * iz, .iw = iz,
                    .u = p->u, .v = p->v, .r = p->light, .g = p->light, .b = p->light,
                    .fog = 1.0f, .lum = p->lum
                };
            }
            const raster_texture *tx = NULL;
            if (q->tex >= 0) {
                const mv_tex *e = &v->tex[q->tex];
                tx = sw && e->xel ? &e->xrt : e->px ? &e->rt : NULL;
            }
            for (int k = 1; k + 1 < n; k++) raster_triangle(&v->rt, &rv[0], &rv[k], &rv[k + 1], tx, q->color);
            if (pt->rec >= 0 && pt->rec < (int)sizeof v->marked && v->marked[pt->rec])
                for (int k = 0; k < n; k++) mark_edge(&v->rt, &rv[k], &rv[(k + 1) % n]);
        }
    }
    SDL_Surface *snapshot = NULL;
    if (v->gpu) {
        if (!raster_gpu_end(v->gpu, &v->view, &v->rt)) return;
        SDL_Surface *picture = raster_gpu_read(v->renderer, v->view.texture);
        if (!picture) return;
        snapshot = SDL_ConvertSurface(picture, SDL_PIXELFORMAT_ARGB8888);
        SDL_DestroySurface(picture);
        if (!snapshot) return;
    }
    for (int j = 0; j < h; j++) {
        int yy = y0 + j;
        if (yy < 0 || yy >= 480) continue;
        const uint32_t *row = snapshot ? (const uint32_t *)((const uint8_t *)snapshot->pixels + (size_t)j * snapshot->pitch) :
                                         v->rt.color + (size_t)j * w;
        for (int i = 0; i < w; i++) {
            int xx = x0 + i;
            if (xx < 0 || xx >= 640 || (snapshot ? !(row[i] >> 24) : v->rt.depth[(size_t)j * w + i] <= 0)) continue;
            if (v->clip && (xx < v->cx0 || xx > v->cx1 || yy < v->cy0 || yy > v->cy1)) continue;
            out[(size_t)yy * 640 + xx] = row[i] | 0xff000000u;
        }
    }
    SDL_DestroySurface(snapshot);
}

int modelview_screen(const modelview *v, int rec, float *sx, float *sy)
{
    if (!v->has || !v->drawn || rec < 0 || rec >= v->gm.nrec) return -1;
    mv_xf t;
    xf_setup(v, &t);
    float c[3];
    xf_point(&t, v->gm.rec[rec][0], v->gm.rec[rec][1], v->gm.rec[rec][2], c);
    if (c[2] < t.nearz) return -1;
    *sx = (float)v->vx0 + t.cx + c[0] * t.f / c[2];
    *sy = (float)v->vy0 + t.cy - c[1] * t.f / c[2];
    return 0;
}

/* the part under (x, y) in the last drawing: its record, -1 none (the original tests each instance's polygons and
 * takes the nearest, 0x100c0efb) */
int modelview_pick(const modelview *v, int x, int y)
{
    if (!v->has || !v->drawn) return -1;
    mv_xf t;
    xf_setup(v, &t);
    float px = (float)x - (float)v->vx0, py = (float)y - (float)v->vy0, best = 0;
    int hit = -1;
    for (int i = 0; i < v->gm.nparts; i++) {
        int mi = v->part_mesh[i];
        if (mi < 0) continue;
        const mv_mesh *ms = &v->mesh[mi];
        const gearmodel_part *pt = &v->gm.part[i];
        for (int j = 0; j < ms->npolys; j++) {
            const mv_poly *q = &ms->p[j];
            float sx[WTB_MAX_POLY], syy[WTB_MAX_POLY], iw[WTB_MAX_POLY];
            int ok = 1;
            for (int k = 0; k < q->n && ok; k++) {
                const wtb_vertex *mv = &ms->v[q->idx[k]];
                float c[3];
                xf_point(&t, mv->x + pt->x, mv->y + pt->y, mv->z + pt->z, c);
                if (c[2] < t.nearz) { ok = 0; break; }
                iw[k] = 1.0f / c[2];
                sx[k] = t.cx + c[0] * t.f * iw[k];
                syy[k] = t.cy - c[1] * t.f * iw[k];
            }
            if (!ok) continue;
            for (int k = 1; k + 1 < q->n; k++) {
                float x0 = sx[0], y0 = syy[0], x1 = sx[k], y1 = syy[k], x2 = sx[k + 1], y2 = syy[k + 1];
                float d = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
                if (d == 0) continue;
                float u = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / d;
                float w = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / d;
                if (u < 0 || w < 0 || u + w > 1) continue;
                float z = iw[0] + u * (iw[k] - iw[0]) + w * (iw[k + 1] - iw[0]);
                if (z > best) { best = z; hit = pt->rec; }
            }
        }
    }
    return hit;
}
