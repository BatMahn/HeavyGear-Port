#include "brf.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static int rd_i32(const unsigned char *d, size_t len, size_t *o, int *v)
{
    if (*o + 4 > len) return -1;
    *v = (int)((unsigned)d[*o] | (unsigned)d[*o + 1] << 8 | (unsigned)d[*o + 2] << 16 | (unsigned)d[*o + 3] << 24);
    *o += 4;
    return 0;
}

static int rd_f32(const unsigned char *d, size_t len, size_t *o, float *v)
{
    int i;
    if (rd_i32(d, len, o, &i)) return -1;
    memcpy(v, &i, 4);
    return 0;
}

static int rd_str(const unsigned char *d, size_t len, size_t *o, char *out, size_t n)
{
    if (*o + n > len) return -1;
    memcpy(out, d + *o, n);
    out[n] = 0;
    *o += n;
    return 0;
}

int brf_parse(const unsigned char *d, size_t len, hg_brf *b)
{
    memset(b, 0, sizeof *b);
    size_t o = 0x1a;
    char skip[64];
    if (rd_str(d, len, &o, b->summary, BRF_TEXT)) return -1;
    if (rd_i32(d, len, &o, &b->ndebrief) || b->ndebrief < 0 || b->ndebrief > 5) return -1;
    for (int i = 0; i < b->ndebrief; i++) {
        brf_debrief *e = &b->debrief[i];
        if (rd_str(d, len, &o, e->name, 32) || rd_str(d, len, &o, e->title, 128) || rd_str(d, len, &o, e->text, BRF_TEXT)) return -1;
    }
    if (rd_i32(d, len, &o, &b->nobjective) || b->nobjective < 0 || b->nobjective > 10) return -1;
    for (int i = 0; i < b->nobjective; i++)
        if (rd_str(d, len, &o, skip, 32) || rd_str(d, len, &o, b->objective_file[i], 13)) return -1;
    if (rd_i32(d, len, &o, &b->nmarker) || b->nmarker < 0 || b->nmarker > 10) return -1;
    for (int i = 0; i < b->nmarker; i++) {
        brf_marker *m = &b->marker[i];
        if (rd_f32(d, len, &o, &m->x) || rd_f32(d, len, &o, &m->y) || rd_str(d, len, &o, m->icon, 13) ||
            rd_str(d, len, &o, m->label, 30)) return -1;
        for (char *c = m->icon; *c; c++) *c = (char)toupper((unsigned char)*c);
    }
    for (int i = 0; i < 4; i++) if (rd_f32(d, len, &o, &b->sit_rect[i])) return -1;
    if (rd_str(d, len, &o, b->situation, BRF_TEXT)) return -1;
    if (rd_i32(d, len, &o, &b->squad) || rd_i32(d, len, &o, &b->nnarration) || b->nnarration < 0 || b->nnarration > 32) return -1;
    for (int i = 0; i < b->nnarration; i++) {
        brf_narration *n = &b->narration[i];
        if (rd_i32(d, len, &o, &n->seconds) || rd_str(d, len, &o, skip, 4) || rd_str(d, len, &o, n->wav, 13)) return -1;
        char *dot = strchr(n->wav, '.');
        if (dot) *dot = 0;
    }
    return 0;
}

static int rd_vec3(const unsigned char *d, size_t len, size_t *o, float v[3])
{
    for (int i = 0; i < 3; i++)
        if (rd_f32(d, len, o, &v[i]) || !isfinite(v[i])) return -1;
    return 0;
}

/* HGSHELL 0x101106dd: six floats, a count, then groups of 13 bytes and nine floats. */
int brf_scene_parse(const unsigned char *d, size_t len, brf_scene *scene)
{
    size_t offset = 0;
    memset(scene, 0, sizeof *scene);
    if (rd_vec3(d, len, &offset, scene->eye) || rd_vec3(d, len, &offset, scene->angle) ||
        rd_i32(d, len, &offset, &scene->nprops) || scene->nprops <= 0 || scene->nprops > BRF_SCENE_MAX ||
        (size_t)scene->nprops > (len - offset) / 49) return -1;
    for (int i = 0; i < scene->nprops; i++) {
        brf_prop *prop = &scene->prop[i];
        char name[14];
        if (rd_str(d, len, &offset, name, 13)) return -1;
        size_t n = strcspn(name, ".");
        if (!n || n >= sizeof prop->model) return -1;
        memcpy(prop->model, name, n);
        if (rd_vec3(d, len, &offset, prop->position) || rd_vec3(d, len, &offset, prop->angle) ||
            rd_vec3(d, len, &offset, prop->scale)) return -1;
    }
    return 0;
}

int brf_scene_load(hg_archive *a, const char *file, brf_scene *scene)
{
    char name[14] = {0};
    size_t n = strcspn(file, ".");
    if (!n || n >= sizeof name) return -1;
    memcpy(name, file, n);
    size_t len;
    /* 0x10110644 looks up type BRF even when the reference ends in .txt. */
    uint8_t *data = hga_load(a, name, "BRF", &len, NULL);
    if (!data) return 1;
    int result = brf_scene_parse(data, len, scene);
    free(data);
    return result;
}
