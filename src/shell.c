#include "shell.h"

#include "garagepic.h"
#include "modelview.h"
#include "gearmodel.h"

#include "barracks.h"
#include "brf.h"
#include "display.h"
#include "garage.h"
#include "pcx.h"
#include "shell_picture.h"
#include "shell_tables.h"
#include "shp.h"
#include "bytes.h"
#include "smk.h"
#include "fsutil.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    int      rec;           /* picture table index */
    int      x, y;          /* absolute top-left (640 x 480) */
    int      w, h;          /* the record's rectangle (0 x 0: the art's own size) */
    int      kind;
    char     stem[9];       /* button: the name without its state letter */
    int      is_pcx, loaded;
    hg_pcx   pcx;
    hg_shape shp;
} element;

/* one screen's (or popup's) elements: every record whose parent chain leads to the root, at its absolute place; a
 * popup's records sit relative to its placement record (B19LOCXY, B72_LOC_: FUN_10028f08's rectangle) */
typedef struct {
    int      root;
    element *el;
    int      nel;
} layer;

/* a list (FUN_10002f9f): the list's picture (B20CLIST), its inner area (*INNR), the selection bar (*SLCT) and its
 * up / down buttons; the selected item sits in the bar, the others above and below it */
#define SHELL_MAX_LISTS 6
typedef struct {
    int    rec, layer;
    char   up[9], down[9];
    int    ix0, iy0, ix1, iy1;      /* inner, absolute */
    int    bx0, by0, bx1, by1;      /* selection bar, absolute */
    int    cx0[3], cx1[3];        /* B65's separate action, modifier and input columns */
    char **item;
    int    n, sel;
} shell_list;

/* the briefing map: the base map with the north and south maps above and below the campaign's front line */
typedef struct {
    int      loaded, ok;
    hg_pcx   base, north, south;
    uint8_t *px;            /* the composite, base.w x base.h */
    int      front;         /* the campaign entry the composite was made for */
} front_map;

/* one Smacker animation of the screen */
typedef struct { smk *m; int x, y, mode, state, frame, shown; double next; uint64_t paused_at; char name[9]; } shell_anim;

struct shell {
    struct SDL_Renderer *renderer;
    hg_archive *a;
    hg_font     font[SHELL_FONTS];
    int         font_tried[SHELL_FONTS];
    int         mission;    /* campaign table entry */
    float       own_front[19];  /* the game's own front line (FUN_10112881 outside the story) */
    int         has_own_front, own_front_gen, front_region;
    hg_brf      brf;
    int         has_brf;
    modelview  *brief_scene;
    int         brief_ready;
    uint64_t    brief_started;
    modelview  *lobby_gear;
    float       lobby_gear_pos[3];
    int         lobby_has_gear;
    int         outcome;        /* the last mission's: 2 accomplished, 1 failed, -1 none */
    front_map   map4, map5, map62; /* Tour mission command, briefing and situation maps */
    hg_shape    mapov;          /* B05MAPOV, the map's frame */
    int         mapov_tried;
    hg_shape    map_pin;        /* B05SGEAR, the selected Tour region */
    int         map_pin_tried;
    front_map   map16;          /* training's (B16_BASE ...), its frame B16MAPOV (src/modes) */
    hg_shape    mapov16;
    int         mapov16_tried;
    int32_t     tour_points[8];
    int         tour_unit, new_tour_unit;
    shell_barracks *bar;        /* the barracks' contents (src/barracks.h), NULL none */
    struct { int rec, is_pcx; hg_pcx pcx; hg_shape shp; } pic[48];   /* pictures drawn by record (draw_rec) */
    int         npic;
    struct { char stem[16]; char text[48]; } spin[16];   /* spinners' current items (shell_set_spinner) */
    int         nspin;
    const char *credits;        /* the credits' text (B67) and its scroll, pixels up from the start */
    int         credits_dy;
    layer       lay[2];         /* the screen and a popup over it */
    int         nlay;
    shell_list  list[SHELL_MAX_LISTS];
    int         nlist;
    struct { int on, x0, y0, x1, y1, max, cursor; char text[64]; } edit;
    struct { int on, x0, y0, x1, y1; char text[512]; } box;
    struct { int layer, x0, y0, x1, y1; char text[64]; } tbox[SHELL_TBOXES];   /* more FUN_100140a7 boxes */
    unsigned display;
    struct { int on, x0, y0, x1, y1, colour; char text[1024]; } area[SHELL_AREAS];   /* shell_area_set */
    char        hidden[16][9];   /* buttons not shown (FUN_1000fdec: the button's +0x88) */
    int         nhidden;
    char        disabled[16][9];  /* buttons disabled (the control's +0x48 / +0x4c): their D art, no clicks */
    int         ndisabled;
    uint32_t    seed;             /* the C library's rand (MSVC), seeded with time() as the shell does */
    uint8_t     pal[256][3];
    int         mx, my, down;
    char        pressed[9];
    char        clicked[9];
    /* the screen's Smacker animations (FUN_10031e3d / FUN_10032469) */
    shell_anim  anim[8];
    char        stats[256];
    char        objtext[2048];
    debrief_list score;
    /* the briefing's squad panel (shell_set_squad) */
    char        sq_name[2][32], sq_gear[3][32];
    int         sq_face[2];
    hg_pcx      sq_pcx[2];
    int         sq_pcx_for[2];
    int         nanim;
    uint64_t    now;
    /* the gear editor (shell_set_garage) */
    char        g_cat[9];
    char        g_item[40][256];
    int         g_n;
    int         g_ids[40];    /* the items' equipment ids (shell_garage_ids), -1 unknown */
    garagepic  *g_pics;
    uint64_t    g_spin_t;     /* the list's turner's last time (0: stopped) */
    char        g_prty[40];   /* the statistics panel (shell_garage_panel) */
    char        g_weap[16][8];
    int         g_wcol[16], g_nweap;
    char        g_stats[256];
    int         g_stats_offset;
    char        g_hp[24], g_type[24];
    char        g_upper[24], g_thick[24], g_lower[24];
    int         g_detail_on, g_detail_id, g_detail_level;
    unsigned    g_detail_options;
    uint8_t     g_marked[96];
    char        g_gear[32];
    char        g_gdf[2];
    modelview  *g_view;
    float       g_place[3], g_turn;
    modelview  *b_view;               /* the briefing's gear (FUN_1008f28f's view) */
    int         b_has;
    int         b_dark;               /* the gear's tech is over the game's level (+0xb8 > +0xbc) */
    uint64_t    b_blink;              /* when the launch button's hover began (its 400 ms timer, 0x10094d2e) */
    float       b_place[3], b_turn;
    char        b_weap[16][12];
    int         b_nweap;
};

/* the screens' animations (the builders' tables for FUN_100158a0: picture record, mode, buffered): B02 (FUN_1013a75a),
 * B09 (FUN_10145eff), B15 the landship (FUN_1014765e). Modes (FUN_100323c3): 0 once, 1 loop, 2 loop with rests, 3 once
 * for an action that waits for it, 4 still until an action plays it */
static const struct { const char *root; int n; int rec[5], mode[5]; } screen_anims[] = {
    {"B02UNDER", 5, {0x45, 0x46, 0x48, 0x49, 0x47}, {1, 1, 4, 4, 4}},
    {"B09UNDER", 5, {0x21f, 0x222, 0x21e, 0x220, 0x221}, {2, 1, 4, 4, 4}},
    {"B15UNDER", 5, {0x241, 0x242, 0x23e, 0x23f, 0x240}, {1, 1, 4, 4, 4}},
};

static void anim_mode(shell *s, int i, int mode)
{
    if (i < 0 || i >= s->nanim) return;
    s->anim[i].mode = mode;
    /* FUN_100323c3: 0, 1 and 3 play; 2 and 4 wait */
    s->anim[i].state = mode == 2 || mode == 4 ? 1 : 0;
    s->anim[i].paused_at = s->now;
}

static void anims_free(shell *s)
{
    for (int i = 0; i < s->nanim; i++) smk_free(s->anim[i].m);
    s->nanim = 0;
}

static void anims_load(shell *s, const char *root)
{
    anims_free(s);
    for (size_t t = 0; t < sizeof screen_anims / sizeof screen_anims[0]; t++) {
        if (strcmp(screen_anims[t].root, root)) continue;
        char dir[1200], fn[32], path[1300];
        if (fs_find_ci(hga_dir(s->a), "SMK", dir, sizeof dir)) return;
        for (int k = 0; k < screen_anims[t].n && s->nanim < 8; k++) {
            const shell_picture *p = &shell_pictures[screen_anims[t].rec[k]];
            snprintf(fn, sizeof fn, "%s.SMK", p->name);
            size_t len;
            uint8_t *d = fs_find_ci(dir, fn, path, sizeof path) ? NULL : fs_read_all(path, &len);
            smk *m = d ? smk_open(d, len) : NULL;
            /* a missing file keeps the slot (the actions name slots by number) */
            int i = s->nanim++;
            memset(&s->anim[i], 0, sizeof s->anim[i]);
            s->anim[i].m = m;
            s->anim[i].x = p->x0; s->anim[i].y = p->y0;
            snprintf(s->anim[i].name, sizeof s->anim[i].name, "%s", p->name);
            anim_mode(s, i, screen_anims[t].mode[k]);
            s->anim[i].next = (double)s->now;
        }
    }
}

void shell_anim_play(shell *s, int slot, int mode) { anim_mode(s, slot, mode); }

const char *shell_anim_name(const shell *s, int slot)
{
    return slot >= 0 && slot < s->nanim ? s->anim[slot].name : NULL;
}

int shell_anim_busy(const shell *s)
{
    for (int i = 0; i < s->nanim; i++)
        if (s->anim[i].m && s->anim[i].mode == 3 && s->anim[i].state == 0) return 1;
    return 0;
}

/* FUN_10032469, at the files' 15 frames a second (SmackWait) */
void shell_anim_tick(shell *s, uint64_t ms)
{
    s->now = ms;
    for (int i = 0; i < s->nanim; i++) {
        shell_anim *a = &s->anim[i];
        if (!a->m) continue;
        if (a->mode == 2 && a->state == 1) {
            /* resting: once more than 5 whole seconds have passed (time()), a roll each pass of the loop:
             * (rand() & 0xfffff) == 0, MSVC's rand being 15 bits: 1 in 32768 (FUN_10032469, its C library's rand
             * seeded with time() at the start, FUN_1002fb63) */
            if ((int64_t)(ms / 1000) - (int64_t)(a->paused_at / 1000) > 5) {
                s->seed = s->seed * 214013u + 2531011u;
                if (((s->seed >> 16) & 0x7fff & 0xfffff) == 0) a->state = 0;
            }
            continue;
        }
        if (a->state != 0 || (double)ms < a->next) continue;
        if (smk_frame(a->m, a->frame)) { a->state = 2; continue; }
        a->shown = 1;
        a->next = (a->next < (double)ms - 500 ? (double)ms : a->next) + smk_frame_ms(a->m);
        if (a->frame < smk_frames(a->m) - 1) { a->frame++; continue; }
        switch (a->mode) {
        case 0: a->state = 2; break;
        case 1: a->frame = 0; break;
        case 2: a->paused_at = ms; a->state = 1; a->frame = 0; break;
        case 3: a->state = 2; break;
        default: a->state = 2;
        }
    }
}

static void draw_anims(shell *s, uint32_t *out)
{
    for (int i = 0; i < s->nanim; i++) {
        shell_anim *a = &s->anim[i];
        if (!a->m || !a->shown) continue;
        int w = smk_width(a->m), h = smk_height(a->m);
        const uint8_t *px = smk_pixels(a->m);
        for (int y = 0; y < h; y++) {
            int yy = a->y + y;
            if (yy < 0 || yy >= 480) continue;
            for (int x = 0; x < w; x++) {
                int xx = a->x + x;
                if (xx < 0 || xx >= 640) continue;
                /* the indices go into the screen's buffer: the screen's palette */
                const uint8_t *c = s->pal[px[y * w + x]];
                out[yy * 640 + xx] = 0xff000000u | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
            }
        }
    }
}

static int root_of(int i)
{
    for (int guard = 0; guard < 16; guard++) {
        int p = shell_pictures[i].parent;
        if (p < 0 || p >= SHELL_PICTURES) return -1;
        if (p == i) return i;
        i = p;
    }
    return -1;
}

static void abs_pos(int i, int *x, int *y)
{
    *x = 0; *y = 0;
    for (int guard = 0; guard < 16; guard++) {
        int p = shell_pictures[i].parent;
        if (p < 0 || p == i) return;
        *x += shell_pictures[i].x0; *y += shell_pictures[i].y0;
        i = p;
    }
}

static void load_art(shell *s, element *e)
{
    const shell_picture *p = &shell_pictures[e->rec];
    if (e->loaded || !p->name[0]) return;
    e->loaded = 1;
    size_t len;
    if (!strcmp(p->ext, "PCX")) {
        uint8_t *d = hga_load(s->a, p->name, "PCX", &len, NULL);
        if (d && !pcx_parse(d, len, &e->pcx)) e->is_pcx = 1;
        free(d);
    } else if (!strcmp(p->ext, "SHP")) {
        uint8_t *d = hga_load(s->a, p->name, "SHP", &len, NULL);
        if (d) shp_parse(d, len, 0, &e->shp);
        free(d);
    }
}

static void free_layer(layer *l)
{
    for (int i = 0; i < l->nel; i++) { pcx_free(&l->el[i].pcx); shp_free(&l->el[i].shp); }
    free(l->el);
    memset(l, 0, sizeof *l);
    l->root = -1;
}

static void free_list(shell_list *l)
{
    for (int j = 0; j < l->n; j++) free(l->item[j]);
    free(l->item);
    memset(l, 0, sizeof *l);
}

static void free_widgets(shell *s)
{
    for (int i = 0; i < s->nlist; i++) free_list(&s->list[i]);
    s->nlist = 0;
    s->nspin = 0;
    s->edit.on = 0;
    s->box.on = 0;
    memset(s->tbox, 0, sizeof s->tbox);
    for (int i = 0; i < SHELL_AREAS; i++) s->area[i].on = 0;
}

static void free_screen(shell *s)
{
    s->g_detail_on = 0;
    s->nhidden = 0;
    s->ndisabled = 0;
    for (int i = 0; i < 2; i++) free_layer(&s->lay[i]);
    s->nlay = 0;
    free_widgets(s);
}

shell *shell_open(hg_archive *a)
{
    shell *s = calloc(1, sizeof *s);
    if (s) {
        s->a = a;
        s->lay[0].root = s->lay[1].root = -1;
        s->tour_unit = s->new_tour_unit = -1;
        s->mission = 1;
        s->outcome = -1;
        s->seed = (uint32_t)time(NULL);
    }
    return s;
}

static void map_free(front_map *m)
{
    pcx_free(&m->base); pcx_free(&m->north); pcx_free(&m->south);
    free(m->px);
    memset(m, 0, sizeof *m);
}

void shell_renderer(shell *s, struct SDL_Renderer *renderer)
{
    s->renderer = renderer;
}

static modelview *open_modelview(shell *s)
{
    modelview *view = modelview_open(s->a);
    modelview_renderer(view, s->renderer);
    return view;
}

void shell_close(shell *s)
{
    if (!s) return;
    free_screen(s);
    anims_free(s);
    for (int i = 0; i < SHELL_FONTS; i++) fnt_free(&s->font[i]);
    for (int i = 0; i < 2; i++) if (s->sq_pcx_for[i]) pcx_free(&s->sq_pcx[i]);
    modelview_close(s->g_view);
    garagepic_close(s->g_pics);
    modelview_close(s->b_view);
    modelview_close(s->brief_scene);
    modelview_close(s->lobby_gear);
    map_free(&s->map4);
    map_free(&s->map5);
    map_free(&s->map62);
    shp_free(&s->mapov);
    shp_free(&s->map_pin);
    map_free(&s->map16);
    shp_free(&s->mapov16);
    free(s->bar);
    for (int i = 0; i < s->npic; i++) { if (s->pic[i].is_pcx) pcx_free(&s->pic[i].pcx); else shp_free(&s->pic[i].shp); }
    free(s);
}

/* ---- text (HGSHELL FUN_10032e5f / FUN_101833ab) ---- */

static const hg_font *font(shell *s, int i)
{
    if (i < 0 || i >= SHELL_FONTS) return NULL;
    if (!s->font_tried[i]) {
        s->font_tried[i] = 1;
        size_t len;
        uint8_t *d = hga_load(s->a, shell_fonts[i], "FNT", &len, NULL);
        if (d && fnt_parse(d, len, &s->font[i])) memset(&s->font[i], 0, sizeof s->font[i]);
    }
    return s->font[i].glyph ? &s->font[i] : NULL;
}

static int glyph_w(const hg_font *f, unsigned char c)
{
    return c < f->count && f->glyph[c] ? f->width[c] : 0;
}

static void put(const shell *s, uint32_t *out, int x, int y, uint8_t v)
{
    if (x < 0 || y < 0 || x >= 640 || y >= 480) return;
    const uint8_t *c = s->pal[v];
    out[(size_t)y * 640 + x] = 0xff000000u | ((uint32_t)c[0] << 16) | ((uint32_t)c[1] << 8) | c[2];
}

/* one string at (x, y), clipped to the rectangle: glyph bytes go through the window's 256-entry colour table, the
 * identity but for entry 0x0e, the text colour (FUN_10030099, FUN_10034a24); 0xff is not drawn */
static void draw_string(const shell *s, uint32_t *out, const hg_font *f, uint8_t colour, int x, int y,
                        int cx0, int cy0, int cx1, int cy1, const char *str)
{
    for (; *str; str++) {
        unsigned char ch = (unsigned char)*str;
        int w = glyph_w(f, ch);
        for (int j = 0; j < f->height && w; j++)
            for (int i = 0; i < w; i++) {
                uint8_t v = f->glyph[ch][j * w + i];
                if (v == 0x0e) v = colour;
                if (v == 0xff) continue;
                int xx = x + i, yy = y + j;
                if (xx < cx0 || yy < cy0 || xx > cx1 || yy > cy1) continue;
                put(s, out, xx, yy, v);
            }
        x += w;
    }
}

/* left-aligned text in a rectangle (inclusive), as FUN_10032e5f: lines break at '\n' and, past the width, at the
 * last space, tab or '-' (which is dropped; a line without one loses the character that overflowed). A tab becomes
 * 10 - x % 10 '{' glyphs (1 pixel wide and empty in the shell's fonts). Lines start at the top, a font height apart,
 * while they start inside the rectangle. */
static void text_left(shell *s, uint32_t *out, int fi, uint8_t colour, int x0, int y0, int x1, int y1, const char *str)
{
    const hg_font *f = font(s, fi);
    if (!f || !str) return;
    size_t n = strlen(str), cap = n + 1000;
    char *buf = malloc(cap + 1);
    if (!buf) return;
    memcpy(buf, str, n + 1);
    char *p = buf, *end = buf + n;
    int width = x1 - x0 + 1, height = y1 - y0 + 1, y = 0;
    while (p < end && y < height) {
        char *line = p;
        int x = 0;
        while (p < end && *p != '\n') {
            if (*p == '\t') {
                *p = '{';
                int k = 9 - x % 10;
                if (end + k > buf + cap) k = 0;
                memmove(p + 1 + k, p + 1, (size_t)(end - p));
                memset(p + 1, '{', (size_t)k);
                end += k;
                x += (k + 1) * glyph_w(f, '{');
                p += k;
            } else x += glyph_w(f, (unsigned char)*p);
            if (x > width) break;
            p++;
        }
        if (p < end) {
            if (*p == '\n') *p = 0;
            else {
                char *q = p;
                while (q >= line && *q != ' ' && *q != '\t' && *q != '-') q--;
                if (q < line) *p = 0;
                else { *q = 0; p = q; }
            }
        }
        if (*line) draw_string(s, out, f, colour, x0, y0 + y, x0, y0, x1, y1, line);
        y += f->height;
        p++;
    }
    free(buf);
}

/* centred text in a rectangle (FUN_10033a59, as FUN_1003420a): lines break as text_left's (no tab stops); each
 * starts at (width - the width up to the character that overflowed) / 2, so a wrapped line is centred with the
 * words that moved down still counted */
static void text_center(shell *s, uint32_t *out, int fi, uint8_t colour, int x0, int y0, int x1, int y1, const char *str)
{
    const hg_font *f = font(s, fi);
    if (!f || !str) return;
    size_t n = strlen(str);
    char *buf = malloc(n + 1);
    if (!buf) return;
    memcpy(buf, str, n + 1);
    char *p = buf, *end = buf + n;
    int width = x1 - x0 + 1, height = y1 - y0 + 1, y = 0;
    while (p < end && y < height) {
        char *line = p;
        int acc = 0, wl = 0;
        while (p < end && *p != '\n') {
            wl = glyph_w(f, (unsigned char)*p);
            acc += wl;
            if (acc > width) break;
            p++;
        }
        if (p >= end || *p == '\n') wl = 0;
        if (p < end) {
            if (*p == '\n') *p = 0;
            else {
                char *q = p;
                while (q >= line && *q != ' ' && *q != '\t' && *q != '-') q--;
                if (q < line) *p = 0;
                else { *q = 0; p = q; }
            }
        }
        if (*line) draw_string(s, out, f, colour, x0 + (width + wl - acc) / 2, y0 + y, x0, y0, x1, y1, line);
        y += f->height;
        p++;
    }
    free(buf);
}

/* the width of a string in pixels (FUN_10034898) */
static int text_width(shell *s, int fi, const char *str)
{
    const hg_font *f = font(s, fi);
    int x = 0;
    if (!f) return 0;
    for (; *str; str++) x += *str == '\t' ? (10 - x % 10) * glyph_w(f, '{') : glyph_w(f, (unsigned char)*str);
    return x;
}

/* ---- the campaign map (FUN_100af4c3 / FUN_100af954) ---- */

static int load_pcx(hg_archive *a, const char *name, hg_pcx *p)
{
    size_t len;
    uint8_t *d = hga_load(a, name, "PCX", &len, NULL);
    int r = d ? pcx_parse(d, len, p) : -1;
    free(d);
    return r;
}

static const uint8_t *map_pixels(shell *s, front_map *m, const char *base, const char *north, const char *south)
{
    if (!m->loaded) {
        m->loaded = 1;
        m->ok = !load_pcx(s->a, base, &m->base) && !load_pcx(s->a, north, &m->north) && !load_pcx(s->a, south, &m->south) &&
                m->base.px && m->north.px && m->south.px &&
                m->north.w == m->base.w && m->south.w == m->base.w && m->north.h == m->base.h && m->south.h == m->base.h;
        m->front = -1;
    }
    if (!m->ok) return NULL;
    int e = s->mission >= 0 && s->mission < SHELL_CAMPAIGN ? s->mission : 0;
    int key = s->has_own_front ? 1000 + s->own_front_gen : e;
    if (m->px && m->front == key) return m->px;
    int W = m->base.w, H = m->base.h;
    free(m->px);
    m->px = malloc((size_t)W * H);
    if (!m->px) return NULL;
    memcpy(m->px, m->base.px, (size_t)W * H);
    m->front = key;
    /* the front line's heights, clamped to 0..1 */
    float ys[19];
    for (int i = 0; i < 19; i++) {
        float v = s->has_own_front ? s->own_front[i] : shell_front[e][i];
        ys[i] = v >= 0.0f ? (v <= 1.0f ? v : 1.0f) : 0.0f;
    }
    /* each column: t, the line's height there (linear between the table's x positions); the north map down to
     * (t - 0.15 t^2) H, the line in colour 7 at t H, the south map from (0.15 t^2 + 0.7 t + 0.15) H; the base map
     * shows in between */
    /* x87: intermediates in extended precision (double here), stored to floats where the original stores them */
    /* the columns run over the image's bytes per line (272 for the 271-wide B05 maps), which also scales x */
    float fw = (float)m->base.bpl, fh = (float)H;
    const double a = 0.15f, b = 0.7f;
    int k = 0;
    for (float fx = 0.0f; fx < fw; fx += 1.0f) {
        while (k < 18 && (double)shell_front_x[k] < (double)fx / fw) k++;
        float t = ys[0];
        if (fx != 0.0f && k > 0) {
            float slope = (float)(((double)ys[k] - ys[k - 1]) / ((double)shell_front_x[k] - shell_front_x[k - 1]));
            t = (float)(((double)fx / fw - shell_front_x[k - 1]) * slope + ys[k - 1]);
        }
        float top = (float)((t - a * t * t) * fh);
        float bottom = (float)((a * t * t + b * t + a) * fh);
        int x = (int)fx;
        if (x >= W) continue;
        for (int y = 0; y <= (int)top && y < H; y++) m->px[(size_t)y * W + x] = m->north.px[(size_t)y * W + x];
        int ly = (int)((double)fh * t);
        if (ly >= 0 && ly < H) m->px[(size_t)ly * W + x] = 7;
        for (int y = (int)bottom; y < H; y++) if (y >= 0) m->px[(size_t)y * W + x] = m->south.px[(size_t)y * W + x];
    }
    return m->px;
}

static void draw_map(shell *s, uint32_t *out, front_map *m, const char *base, const char *north, const char *south,
                     int x0, int y0)
{
    const uint8_t *px = map_pixels(s, m, base, north, south);
    if (!px) return;
    for (int y = 0; y < m->base.h; y++)
        for (int x = 0; x < m->base.w; x++) put(s, out, x0 + x, y0 + y, px[(size_t)y * m->base.w + x]);
}

static void draw_shape(shell *s, uint32_t *out, const hg_shape *sh, int x, int y)
{
    if (!sh->px) return;
    for (int j = 0; j < sh->h; j++)
        for (int i = 0; i < sh->w; i++)
            if (sh->mask[(size_t)j * sh->w + i]) put(s, out, x + sh->x0 + i, y + sh->y0 + j, sh->px[(size_t)j * sh->w + i]);
}

/* 0x100af3a6 places B05SGEAR at the selected sector and the saved front-line height there. */
static void draw_front_pin(shell *s, uint32_t *out, const front_map *map, int x, int y)
{
    int region = s->front_region;
    if (!s->has_own_front || !map->ok || region < 0 || region >= 17) return;
    if (!s->map_pin_tried) {
        s->map_pin_tried = 1;
        size_t len;
        uint8_t *data = hga_load(s->a, "B05SGEAR", "SHP", &len, NULL);
        if (data) shp_parse(data, len, 0, &s->map_pin);
        free(data);
    }
    float line = fmaxf(0, fminf(1, s->own_front[region]));
    x += (map->base.w / 17) * region;
    y += (int)(map->base.h * line);
    const hg_shape *pin = &s->map_pin;
    draw_shape(s, out, pin, x - pin->x0 - pin->w / 2, y - pin->y0 - pin->h / 2);
}

int shell_set_mission(shell *s, int entry)
{
    if (entry < 0 || entry >= SHELL_CAMPAIGN) return -1;
    s->mission = entry;
    s->has_brf = 0;
    s->brief_ready = 0;
    const char *name = shell_campaign[entry].briefing;
    if (!name[0]) return -1;
    size_t len;
    uint8_t *d = hga_load(s->a, name, "BRF", &len, NULL);
    if (d && !brf_parse(d, len, &s->brf)) s->has_brf = 1;
    free(d);
    return s->has_brf ? 0 : -1;
}

void shell_set_front(shell *s, const float *ys, int region)
{
    s->has_own_front = ys != NULL;
    s->front_region = region;
    if (ys) memcpy(s->own_front, ys, sizeof s->own_front);
    s->own_front_gen = (s->own_front_gen + 1) % 1000;
}

void shell_set_tour_points(shell *s, const int32_t points[8])
{
    memcpy(s->tour_points, points, sizeof s->tour_points);
}

void shell_set_tour_unit(shell *s, int popup, int unit)
{
    if (popup) s->new_tour_unit = unit;
    else s->tour_unit = unit;
}

void shell_set_brf(shell *s, int entry, const struct hg_brf_s *b)
{
    s->mission = entry;
    s->brf = *b;
    s->has_brf = 1;
    s->brief_ready = 0;
}

void shell_set_briefing_scene(shell *s, int part, uint64_t start)
{
    s->brief_ready = 0;
    if (!s->has_brf || part < 0 || part >= s->brf.nobjective) return;
    brf_scene scene;
    if (brf_scene_load(s->a, s->brf.objective_file[part], &scene)) return;
    if (!s->brief_scene) s->brief_scene = open_modelview(s);
    if (s->brief_scene && !modelview_set_briefing(s->brief_scene, &scene)) {
        s->brief_ready = 1;
        s->brief_started = start;
    }
}

const struct hg_brf_s *shell_brf(const shell *s)
{
    return s->has_brf ? &s->brf : NULL;
}

void shell_set_squad(shell *s, const char *name1, int face1, const char *gear1, const char *name2, int face2,
                     const char *gear2, const char *player_gear)
{
    snprintf(s->sq_name[0], sizeof s->sq_name[0], "%s", name1 ? name1 : "");
    snprintf(s->sq_name[1], sizeof s->sq_name[1], "%s", name2 ? name2 : "");
    snprintf(s->sq_gear[0], sizeof s->sq_gear[0], "%s", gear1 ? gear1 : "");
    snprintf(s->sq_gear[1], sizeof s->sq_gear[1], "%s", gear2 ? gear2 : "");
    snprintf(s->sq_gear[2], sizeof s->sq_gear[2], "%s", player_gear ? player_gear : "");
    s->sq_face[0] = face1;
    s->sq_face[1] = face2;
}

static int text_height(shell *s, int fi, int width, const char *str);

void shell_set_briefing_gear(shell *s, const unsigned char *gdf, size_t len, const char (*extra)[9], const float place[3],
                             const char *const *weapons, int nweapons)
{
    if (!s->b_view) s->b_view = open_modelview(s);
    s->b_has = s->b_view && gdf && len && !modelview_set_data(s->b_view, gdf, len, extra);
    for (int k = 0; k < 3; k++) s->b_place[k] = place ? place[k] : 0.0f;
    s->b_turn = 180.0f;
    s->b_nweap = 0;
    for (int i = 0; i < nweapons && i < 16; i++) snprintf(s->b_weap[s->b_nweap++], sizeof s->b_weap[0], "%s", weapons[i]);
}

void shell_briefing_gear_dark(shell *s, int dark)
{
    s->b_dark = dark;
}

void shell_briefing_gear_turn(shell *s, float turn)
{
    s->b_turn = turn;
}

void shell_set_lobby_gear(shell *s, const char *gdf)
{
    s->lobby_has_gear = 0;
    if (!gdf) return;
    gearmodel gm;
    if (gearmodel_load(s->a, gdf, &gm)) return;
    if (!s->lobby_gear) s->lobby_gear = open_modelview(s);
    if (!s->lobby_gear || modelview_set_gear(s->lobby_gear, gdf)) return;
    float height = gm.stand > 0.0f ? gm.stand : 245.0f;
    s->lobby_gear_pos[0] = 0.0f;
    s->lobby_gear_pos[1] = -0.52f * height;
    s->lobby_gear_pos[2] = 2.35f * height;
    s->lobby_has_gear = 1;
}

void shell_set_garage(shell *s, const char *cat, const char *const *items, int n, const char *gear,
                      const unsigned char *gdf, size_t len, const char (*extra)[9])
{
    snprintf(s->g_cat, sizeof s->g_cat, "%s", cat ? cat : "");
    s->g_n = 0;
    for (int i = 0; i < n && i < 40; i++) { s->g_ids[s->g_n] = -1; snprintf(s->g_item[s->g_n++], sizeof s->g_item[0], "%s", items[i]); }
    snprintf(s->g_gear, sizeof s->g_gear, "%s", gear ? gear : "");
    s->g_gdf[0] = gdf && len ? 1 : 0;
    if (!s->g_view) s->g_view = open_modelview(s);
    if (s->g_view && gdf) modelview_set_data(s->g_view, gdf, len, extra);
    if (s->g_view) modelview_mark(s->g_view, s->g_marked);
}

void shell_garage_spin(shell *s, int on, const int *ids, int n, int dragged, uint64_t ms)
{
    if (!on) { s->g_spin_t = 0; return; }
    if (!s->g_spin_t) { s->g_spin_t = ms ? ms : 1; return; }
    float deg = 3.0f * (float)(ms - s->g_spin_t) / 50.0f;
    s->g_spin_t = ms;
    if (!s->g_pics) s->g_pics = garagepic_open(s->a);
    for (int i = 0; i < n; i++) if (ids[i] != dragged) garagepic_turn(s->g_pics, ids[i], deg);
}

void shell_garage_panel(shell *s, const char *priority, const char *const *weapons, const int *colour, int n,
                        const char *stats, int stats_offset, const char *hp, const char *type)
{
    snprintf(s->g_prty, sizeof s->g_prty, "%s", priority ? priority : "");
    s->g_nweap = 0;
    for (int i = 0; i < n && i < 16; i++) {
        snprintf(s->g_weap[i], sizeof s->g_weap[0], "%s", weapons[i]);
        s->g_wcol[i] = colour[i];
        s->g_nweap++;
    }
    snprintf(s->g_stats, sizeof s->g_stats, "%s", stats ? stats : "");
    s->g_stats_offset = stats_offset;
    snprintf(s->g_hp, sizeof s->g_hp, "%s", hp);
    snprintf(s->g_type, sizeof s->g_type, "%s", type);
}

void shell_garage_ids(shell *s, const int *ids, int n)
{
    for (int i = 0; i < s->g_n; i++) s->g_ids[i] = ids && i < n ? ids[i] : -1;
}

void shell_garage_armor(shell *s, const char *upper, const char *thickness, const char *lower)
{
    snprintf(s->g_upper, sizeof s->g_upper, "%s", upper);
    snprintf(s->g_thick, sizeof s->g_thick, "%s", thickness);
    snprintf(s->g_lower, sizeof s->g_lower, "%s", lower);
}

void shell_garage_selection(shell *s, const int rec_item[96], int selected)
{
    for (int i = 0; i < (int)sizeof s->g_marked; i++) s->g_marked[i] = selected >= 0 && rec_item[i] == selected;
    if (s->g_view) modelview_mark(s->g_view, s->g_marked);
}

enum { DETAIL_X = 65, DETAIL_END = 575, DETAIL_TOP = 92, DETAIL_BOTTOM = 391,
       DETAIL_FIRST = 144, DETAIL_LINE = 20, DETAIL_LEFT = 220, DETAIL_RIGHT = 404,
       DETAIL_BUTTON_Y = 358, DETAIL_BUTTON_BOTTOM = 381, DETAIL_OK_X = 331,
       DETAIL_CANCEL_X = 427, DETAIL_BUTTON_W = 94 };

void shell_garage_details(shell *s, int id, unsigned options, int level)
{
    s->g_detail_on = id >= 0;
    s->g_detail_id = id;
    s->g_detail_options = options;
    s->g_detail_level = level;
}

int shell_garage_detail_at(const shell *s, int x, int y)
{
    if (!s->g_detail_on) return SHELL_DETAIL_NONE;
    if (y >= DETAIL_BUTTON_Y && y <= DETAIL_BUTTON_BOTTOM) {
        if (x >= DETAIL_OK_X && x < DETAIL_OK_X + DETAIL_BUTTON_W) return SHELL_DETAIL_ACCEPT;
        if (x >= DETAIL_CANCEL_X && x < DETAIL_CANCEL_X + DETAIL_BUTTON_W) return SHELL_DETAIL_CANCEL;
    }
    if (y < DETAIL_FIRST) return SHELL_DETAIL_NONE;
    int row = (y - DETAIL_FIRST) / DETAIL_LINE;
    garage_detail d;
    if (!garage_detail_read(s->g_detail_id, s->g_detail_options, row, s->g_detail_level, &d) || !d.editable)
        return SHELL_DETAIL_NONE;
    if (x >= DETAIL_LEFT - 12 && x <= DETAIL_LEFT + 12) return row * 2;
    if (x >= DETAIL_RIGHT - 12 && x <= DETAIL_RIGHT + 12) return row * 2 + 1;
    return SHELL_DETAIL_NONE;
}

static void detail_rect(uint32_t *out, int x0, int y0, int x1, int y1, uint32_t colour)
{
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) out[y * 640 + x] = colour;
}

static void garage_draw_details(shell *s, uint32_t *out)
{
    static const int col[4] = {434, 472, 512, 550};
    static const char *const labels[] = {"Load", "Cap", "Str", "Struct"};
    char buf[96];
    detail_rect(out, DETAIL_X, DETAIL_TOP, DETAIL_END, DETAIL_BOTTOM, 0xff6b8290);
    detail_rect(out, DETAIL_X + 2, DETAIL_TOP + 2, DETAIL_END - 2, DETAIL_BOTTOM - 2, 0xff132431);
    detail_rect(out, DETAIL_X + 4, DETAIL_TOP + 4, DETAIL_END - 4, 121, 0xff253c4d);
    snprintf(buf, sizeof buf, "%s Details", garage_name(s->g_detail_id));
    text_left(s, out, 9, 0xfe, 80, 103, 558, 119, buf);
    text_left(s, out, 9, 0xfe, 80, 128, 206, 142, "Component");
    text_center(s, out, 9, 0xfe, DETAIL_LEFT + 9, 128, DETAIL_RIGHT - 9, 142, "Setting");
    for (int i = 0; i < 4; i++) text_center(s, out, 9, 0xfe, col[i] - 22, 128, col[i] + 22, 142, labels[i]);
    for (int row = 0; row < garage_detail_count(s->g_detail_id); row++) {
        garage_detail d;
        garage_detail_read(s->g_detail_id, s->g_detail_options, row, s->g_detail_level, &d);
        int y = DETAIL_FIRST + row * DETAIL_LINE;
        detail_rect(out, 73, y, 567, y + DETAIL_LINE - 2, row & 1 ? 0xff1a2e3b : 0xff203645);
        text_left(s, out, 9, 0xfe, 80, y + 3, 206, y + 17, d.name);
        text_center(s, out, 9, 0xfe, DETAIL_LEFT + 9, y + 3, DETAIL_RIGHT - 9, y + 17, d.value);
        if (d.editable) {
            detail_rect(out, DETAIL_LEFT - 10, y + 1, DETAIL_LEFT + 10, y + 16, 0xff34505d);
            detail_rect(out, DETAIL_RIGHT - 10, y + 1, DETAIL_RIGHT + 10, y + 16, 0xff34505d);
            text_center(s, out, 9, 0xfe, DETAIL_LEFT - 8, y + 3, DETAIL_LEFT + 8, y + 17, "<");
            text_center(s, out, 9, 0xfe, DETAIL_RIGHT - 8, y + 3, DETAIL_RIGHT + 8, y + 17, ">");
        }
        const int value[4] = {d.load, d.capacity, d.strength, d.structure};
        for (int i = 0; i < 4; i++) {
            snprintf(buf, sizeof buf, "%d", value[i]);
            text_center(s, out, 9, 0xfe, col[i] - 19, y + 3, col[i] + 19, y + 17, buf);
        }
    }
    detail_rect(out, DETAIL_OK_X, DETAIL_BUTTON_Y, DETAIL_OK_X + DETAIL_BUTTON_W - 1, DETAIL_BUTTON_BOTTOM, 0xff335858);
    detail_rect(out, DETAIL_CANCEL_X, DETAIL_BUTTON_Y, DETAIL_CANCEL_X + DETAIL_BUTTON_W - 1, DETAIL_BUTTON_BOTTOM, 0xff2a4254);
    text_center(s, out, 9, 0xfe, DETAIL_OK_X, DETAIL_BUTTON_Y + 6, DETAIL_OK_X + DETAIL_BUTTON_W - 1, DETAIL_BUTTON_BOTTOM, "Accept");
    text_center(s, out, 9, 0xfe, DETAIL_CANCEL_X, DETAIL_BUTTON_Y + 6, DETAIL_CANCEL_X + DETAIL_BUTTON_W - 1, DETAIL_BUTTON_BOTTOM, "Cancel");
}

void shell_garage_view(shell *s, const float place[3], float turn)
{
    for (int k = 0; k < 3; k++) s->g_place[k] = place[k];
    s->g_turn = turn;
}

/* the left list's layout (as drawn below) */
#define GL_X0 (4 + 0x70)
#define GL_X1 (4 + 0xce)
#define GL_Y0 (79 + 0x19)
#define GL_Y1 (79 + 0x173)

static int item_h(shell *s, const char *t)
{
    int h = text_height(s, 9, GL_X1 - GL_X0 + 1, t);
    return h > ((0x65 - 5) + 1) * 3 / 2 ? h : ((0x65 - 5) + 1) * 3 / 2;
}

int shell_garage_screen(shell *s, int rec, float *x, float *y)
{
    return s->g_view && s->g_gdf[0] ? modelview_screen(s->g_view, rec, x, y) : -1;
}

int shell_garage_model_pick(shell *s, int x, int y)
{
    return s->g_view && s->g_gdf[0] ? modelview_pick(s->g_view, x, y) : -1;
}

int shell_garage_pick(shell *s, int x, int y)
{
    if (x < 4 + 5 || x > GL_X1 || y < GL_Y0 || y > GL_Y1) return -1;
    int yy = GL_Y0;
    for (int i = 0; i < s->g_n; i++) {
        int h = item_h(s, s->g_item[i]);
        if (y < yy + h) return i;
        yy += h;
    }
    return -1;
}

void shell_set_objectives(shell *s, const char *text)
{
    snprintf(s->objtext, sizeof s->objtext, "%s", text ? text : "");
}

void shell_set_score(shell *s, const debrief_list *l)
{
    if (l) s->score = *l;
    else memset(&s->score, 0, sizeof s->score);
}

void shell_set_stats(shell *s, const char *text)
{
    snprintf(s->stats, sizeof s->stats, "%s", text ? text : "");
}

void shell_set_outcome(shell *s, int outcome)
{
    s->outcome = outcome;
}

int shell_mission(const shell *s)
{
    return s->mission;
}

const char *shell_mission_scenario(const shell *s)
{
    return shell_campaign[s->mission].scenario;
}

static int find_root(const char *root)
{
    for (int i = 0; i < SHELL_PICTURES; i++)
        if (!strcmp(shell_pictures[i].name, root) && shell_pictures[i].parent == i) return i;
    return -1;
}

static int find_child(int parent, const char *suffix)
{
    size_t n = strlen(suffix);
    for (int i = 0; i < SHELL_PICTURES; i++) {
        size_t m = strlen(shell_pictures[i].name);
        if (i != parent && shell_pictures[i].parent == parent && m >= n && !strcmp(shell_pictures[i].name + m - n, suffix))
            return i;
    }
    return -1;
}

static int find_rec(const char *name)
{
    for (int i = 0; i < SHELL_PICTURES; i++) if (!strcmp(shell_pictures[i].name, name)) return i;
    return -1;
}

static void build_layer(shell *s, layer *l, int r, int ox, int oy)
{
    l->root = r;
    l->el = calloc(SHELL_PICTURES, sizeof *l->el);
    l->nel = 0;
    for (int i = 0; i < SHELL_PICTURES; i++) {
        if (root_of(i) != r) continue;
        const shell_picture *p = &shell_pictures[i];
        element *e = &l->el[l->nel++];
        e->rec = i;
        e->kind = p->kind;
        abs_pos(i, &e->x, &e->y);
        e->x += ox; e->y += oy;
        e->w = p->x1 - p->x0 + 1; e->h = p->y1 - p->y0 + 1;
        if (p->x1 == 0 && p->y1 == 0) e->w = e->h = 0;
        size_t n = strlen(p->name);
        if (p->kind >= 1 && p->kind <= 4 && n > 1) { memcpy(e->stem, p->name, n - 1); e->stem[n - 1] = 0; }
        load_art(s, e);
    }
}

int shell_goto(shell *s, const char *root)
{
    int r = find_root(root);
    if (r < 0) return -1;
    free_screen(s);
    build_layer(s, &s->lay[0], r, 0, 0);
    s->nlay = 1;
    memset(s->pal, 0, sizeof s->pal);
    const layer *l = &s->lay[0];
    if (l->nel && l->el[0].is_pcx && l->el[0].pcx.has_pal) memcpy(s->pal, l->el[0].pcx.pal, sizeof s->pal);
    s->pressed[0] = 0;
    anims_load(s, root);
    return 0;
}

int shell_popup(shell *s, const char *root)
{
    int r = find_root(root);
    if (r < 0 || !s->nlay) return -1;
    shell_popup_close(s);
    /* placed at its placement record: the root's kind-0 child named *LOC* */
    int ox = 0, oy = 0;
    for (int i = 0; i < SHELL_PICTURES; i++)
        if (shell_pictures[i].parent == r && i != r && shell_pictures[i].kind == 0 && strstr(shell_pictures[i].name, "LOC")) {
            ox = shell_pictures[i].x0; oy = shell_pictures[i].y0;
            break;
        }
    build_layer(s, &s->lay[1], r, ox, oy);
    /* the popup's place record itself is not a picture to draw */
    s->nlay = 2;
    s->pressed[0] = 0;
    return 0;
}

void shell_popup_close(shell *s)
{
    if (s->nlay < 2) return;
    /* Popup lists are appended after the underlying screen's lists. */
    while (s->nlist && s->list[s->nlist - 1].layer == 2) free_list(&s->list[--s->nlist]);
    free_layer(&s->lay[1]);
    s->nlay = 1;
    s->edit.on = 0;
    s->box.on = 0;
    for (int i = 0; i < SHELL_TBOXES; i++) if (s->tbox[i].layer == 2) s->tbox[i].layer = 0;
}

const char *shell_screen(const shell *s)
{
    return s->nlay && s->lay[0].root >= 0 ? shell_pictures[s->lay[0].root].name : "";
}

const char *shell_popup_name(const shell *s)
{
    return s->nlay > 1 ? shell_pictures[s->lay[1].root].name : NULL;
}

static const element *find_el(const shell *s, int rec)
{
    for (int k = s->nlay - 1; k >= 0; k--)
        for (int i = 0; i < s->lay[k].nel; i++) if (s->lay[k].el[i].rec == rec) return &s->lay[k].el[i];
    return NULL;
}

/* ---- lists ---- */

static shell_list *list_of(shell *s, const char *name)
{
    for (int i = 0; i < s->nlist; i++) if (!strcmp(shell_pictures[s->list[i].rec].name, name)) return &s->list[i];
    return NULL;
}

int shell_list_set(shell *s, const char *name, const char *const *items, int n, int sel)
{
    char **copy = n > 0 ? calloc((size_t)n, sizeof *copy) : NULL;
    if (n > 0 && !copy) return -1;
    for (int j = 0; j < n; j++) {
        copy[j] = strdup(items[j]);
        if (copy[j]) continue;
        for (int k = 0; k < j; k++) free(copy[k]);
        free(copy);
        return -1;
    }
    shell_list *l = list_of(s, name);
    if (!l) {
        int r = find_rec(name);
        const element *e = r >= 0 ? find_el(s, r) : NULL;
        int in = r >= 0 ? find_child(r, "INNR") : -1, bar = r >= 0 ? find_child(r, "SLCT") : -1;
        if (r >= 0 && !strcmp(name, "B65OLIST")) in = find_child(r, "TINR");
        if (r >= 0 && in < 0) in = find_child(r, "INNER");   /* B16INNER */
        if (r >= 0 && bar < 0) bar = find_child(r, "SELCT");  /* B16SELCT */
        if (!e || in < 0 || bar < 0 || s->nlist >= SHELL_MAX_LISTS) {
            for (int j = 0; j < n; j++) free(copy[j]);
            free(copy);
            return -1;
        }
        l = &s->list[s->nlist++];
        memset(l, 0, sizeof *l);
        l->rec = r;
        l->layer = root_of(r) == s->lay[0].root ? 1 : 2;
        const shell_picture *pi = &shell_pictures[in], *pb = &shell_pictures[bar];
        l->ix0 = e->x + pi->x0; l->iy0 = e->y + pi->y0; l->ix1 = e->x + pi->x1; l->iy1 = e->y + pi->y1;
        l->bx0 = e->x + pb->x0; l->by0 = e->y + pb->y0; l->bx1 = e->x + pb->x1; l->by1 = e->y + pb->y1;
        if (!strcmp(name, "B65OLIST")) {
            static const char *const suffix[] = {"AINR", "MINR", "IINR"};
            for (int k = 0; k < 3; k++) {
                int cell = find_child(r, suffix[k]);
                if (cell < 0) continue;
                l->cx0[k] = e->x + shell_pictures[cell].x0;
                l->cx1[k] = e->x + shell_pictures[cell].x1;
            }
        }
        /* its buttons in table order: up, then down */
        for (int i = 0; i < SHELL_PICTURES; i++) {
            const shell_picture *p = &shell_pictures[i];
            if (p->parent != r || p->kind != 2) continue;
            size_t m = strlen(p->name);
            char *dst = !l->up[0] ? l->up : !l->down[0] ? l->down : NULL;
            if (dst && m > 1) { memcpy(dst, p->name, m - 1); dst[m - 1] = 0; }
        }
    }
    for (int j = 0; j < l->n; j++) free(l->item[j]);
    free(l->item);
    l->item = copy;
    l->n = n;
    l->sel = n ? (sel < 0 ? 0 : sel >= l->n ? l->n - 1 : sel) : -1;
    return 0;
}

int shell_list_selected(const shell *s, const char *name)
{
    const shell_list *l = list_of((shell *)s, name);
    return l ? l->sel : -1;
}

void shell_list_select(shell *s, const char *name, int sel)
{
    shell_list *l = list_of(s, name);
    if (l && l->n) l->sel = sel < 0 ? 0 : sel >= l->n ? l->n - 1 : sel;
}

/* ---- text entry (FUN_10013137) and text box (FUN_100140a7) ---- */

int shell_edit_set(shell *s, int x0, int y0, int x1, int y1, int max, const char *text)
{
    s->edit.on = 1;
    s->edit.x0 = x0; s->edit.y0 = y0; s->edit.x1 = x1; s->edit.y1 = y1;
    s->edit.max = max < (int)sizeof s->edit.text - 1 ? max : (int)sizeof s->edit.text - 1;
    snprintf(s->edit.text, sizeof s->edit.text, "%s", text ? text : "");
    s->edit.cursor = (int)strlen(s->edit.text);
    return 0;
}

const char *shell_edit_text(const shell *s)
{
    return s->edit.on ? s->edit.text : "";
}

/* FUN_100132f0: Backspace deletes before the cursor, Left / Right move it, Delete deletes at it, a character goes
 * in at it while the text is shorter than the maximum (Tab, Return and line feed are not taken) */
void shell_key(shell *s, int key)
{
    if (s->brief_ready && s->nlay == 1) {
        /* 0x10071ce2: camera angles in five-degree steps, translation in 100-unit steps. */
        static const struct { int key; float eye[3], angle[3]; } move[] = {
            {SHELL_KEY_LEFT,      {0},            {0, -5, 0}},
            {SHELL_KEY_RIGHT,     {0},            {0,  5, 0}},
            {SHELL_KEY_UP,        {0},            {5,  0, 0}},
            {SHELL_KEY_DOWN,      {0},           {-5,  0, 0}},
            {SHELL_KEY_PAD2,      {0, 0,  100},   {0}},
            {SHELL_KEY_PAD8,      {0, 0, -100},   {0}},
            {SHELL_KEY_PAD4,      {-100, 0, 0},   {0}},
            {SHELL_KEY_PAD6,      { 100, 0, 0},   {0}},
            {SHELL_KEY_PAD_PLUS,  {0,  100, 0},   {0}},
            {SHELL_KEY_PAD_MINUS, {0, -100, 0},   {0}}
        };
        for (size_t i = 0; i < sizeof move / sizeof move[0]; i++) {
            if (key != move[i].key) continue;
            modelview_offset_briefing(s->brief_scene, move[i].eye, move[i].angle);
            return;
        }
    }
    if (!s->edit.on) return;
    char *t = s->edit.text;
    int n = (int)strlen(t), c = s->edit.cursor;
    if (key == SHELL_KEY_BACKSPACE) { if (c > 0) { memmove(t + c - 1, t + c, (size_t)(n - c + 1)); s->edit.cursor--; } }
    else if (key == SHELL_KEY_LEFT) { if (c > 0) s->edit.cursor--; }
    else if (key == SHELL_KEY_RIGHT) { if (c < n) s->edit.cursor++; }
    else if (key == SHELL_KEY_DELETE) { if (c < n) memmove(t + c, t + c + 1, (size_t)(n - c)); }
}

void shell_char(shell *s, int ch)
{
    if (!s->edit.on || ch == '\b' || ch == '\n' || ch == '\t' || ch == '\r' || ch < 32 || ch > 255) return;
    char *t = s->edit.text;
    int n = (int)strlen(t), c = s->edit.cursor;
    if (n >= s->edit.max) return;
    memmove(t + c + 1, t + c, (size_t)(n - c + 1));
    t[c] = (char)ch;
    s->edit.cursor++;
}

int shell_tbox_set(shell *s, int k, int x0, int y0, int x1, int y1, const char *text)
{
    if (k < 0 || k >= SHELL_TBOXES) return -1;
    s->tbox[k].layer = text ? s->nlay : 0;
    s->tbox[k].x0 = x0; s->tbox[k].y0 = y0; s->tbox[k].x1 = x1; s->tbox[k].y1 = y1;
    snprintf(s->tbox[k].text, sizeof s->tbox[k].text, "%s", text ? text : "");
    return 0;
}

int shell_area_set(shell *s, int slot, int x0, int y0, int x1, int y1, int colour, const char *text)
{
    if (slot < 0 || slot >= SHELL_AREAS) return -1;
    s->area[slot].on = text != NULL;
    s->area[slot].x0 = x0; s->area[slot].y0 = y0; s->area[slot].x1 = x1; s->area[slot].y1 = y1;
    s->area[slot].colour = colour;
    snprintf(s->area[slot].text, sizeof s->area[slot].text, "%s", text ? text : "");
    return 0;
}

int shell_box_set(shell *s, int x0, int y0, int x1, int y1, const char *text)
{
    s->box.on = 1;
    s->box.x0 = x0; s->box.y0 = y0; s->box.x1 = x1; s->box.y1 = y1;
    snprintf(s->box.text, sizeof s->box.text, "%s", text ? text : "");
    return 0;
}

/* the button stem under (x, y): a rest (kind 2) record of a button group that contains the point, in the top
 * layer (a popup takes the mouse) */
static int is_hidden(const shell *s, const char *stem)
{
    for (int i = 0; i < s->nhidden; i++) if (!strcmp(s->hidden[i], stem)) return 1;
    return 0;
}

void shell_hide(shell *s, const char *stem)
{
    if (s->nhidden < 16 && !is_hidden(s, stem)) snprintf(s->hidden[s->nhidden++], sizeof s->hidden[0], "%s", stem);
}

void shell_show(shell *s, const char *stem)
{
    for (int i = 0; i < s->nhidden; i++)
        if (!strcmp(s->hidden[i], stem)) {
            memmove(s->hidden[i], s->hidden[i + 1], (size_t)(s->nhidden - i - 1) * sizeof s->hidden[0]);
            s->nhidden--;
            return;
        }
}

static int is_disabled(const shell *s, const char *stem)
{
    for (int i = 0; i < s->ndisabled; i++) if (!strcmp(s->disabled[i], stem)) return 1;
    return 0;
}

void shell_disable(shell *s, const char *stem, int off)
{
    int i = 0;
    while (i < s->ndisabled && strcmp(s->disabled[i], stem)) i++;
    if (off && i == s->ndisabled && s->ndisabled < 16) snprintf(s->disabled[s->ndisabled++], sizeof s->disabled[0], "%s", stem);
    if (!off && i < s->ndisabled) { memmove(s->disabled[i], s->disabled[i + 1], (size_t)(s->ndisabled - i - 1) * sizeof s->disabled[0]); s->ndisabled--; }
}

static const char *hit(const shell *s, int x, int y)
{
    if (!s->nlay) return NULL;
    const layer *l = &s->lay[s->nlay - 1];
    for (int i = l->nel - 1; i >= 0; i--) {
        const element *e = &l->el[i];
        if (e->kind != 2 || !e->stem[0] || !e->w || is_hidden(s, e->stem)) continue;
        if (x >= e->x && y >= e->y && x < e->x + e->w && y < e->y + e->h) return is_disabled(s, e->stem) ? NULL : e->stem;
    }
    return NULL;
}

int shell_button_at(const shell *s, int x, int y)
{
    return hit(s, x, y) != NULL;
}

const char *shell_mouse(shell *s, int x, int y, int down)
{
    s->mx = x; s->my = y;
    const char *h = hit(s, x, y);
    const char *ret = NULL;
    if (down && !s->down) snprintf(s->pressed, sizeof s->pressed, "%s", h ? h : "");
    if (!down && s->down) {
        if (h && s->pressed[0] && !strcmp(h, s->pressed)) {
            snprintf(s->clicked, sizeof s->clicked, "%s", h);
            ret = s->clicked;
            /* a list's arrows move its selection (FUN_100030e6) */
            for (int i = 0; i < s->nlist; i++) {
                shell_list *l = &s->list[i];
                if (!strcmp(h, l->up) && l->sel > 0) l->sel--;
                if (!strcmp(h, l->down) && l->sel < l->n - 1) l->sel++;
            }
        }
        s->pressed[0] = 0;
    }
    s->down = down;
    return ret;
}

void shell_cancel_mouse(shell *s)
{
    s->down = 0;
    s->pressed[0] = 0;
}

static void blit_idx(uint32_t *out, const uint8_t (*pal)[3], const uint8_t *px, const uint8_t *mask, int w, int h,
                     int x, int y, int clipw, int cliph)
{
    if (clipw <= 0 || clipw > w) clipw = w;
    if (cliph <= 0 || cliph > h) cliph = h;
    for (int j = 0; j < cliph; j++) {
        int yy = y + j;
        if (yy < 0 || yy >= 480) continue;
        for (int i = 0; i < clipw; i++) {
            int xx = x + i;
            if (xx < 0 || xx >= 640) continue;
            size_t o = (size_t)j * w + i;
            if (mask && !mask[o]) continue;
            const uint8_t *c = pal[px[o]];
            out[(size_t)yy * 640 + xx] = 0xff000000u | ((uint32_t)c[0] << 16) | ((uint32_t)c[1] << 8) | c[2];
        }
    }
}

static void draw_pcx(shell *s, uint32_t *out, const hg_pcx *pcx, int x, int y, int w, int h)
{
    if (pcx->px) {
        blit_idx(out, (const uint8_t (*)[3])s->pal, pcx->px, NULL, pcx->w, pcx->h, x, y, w, h);
    } else if (pcx->rgb) {
        if (w <= 0 || w > pcx->w) w = pcx->w;
        if (h <= 0 || h > pcx->h) h = pcx->h;
        for (int dy = 0; dy < h; dy++) {
            int yy = y + dy;
            if (yy < 0 || yy >= 480) continue;
            for (int dx = 0; dx < w; dx++) {
                int xx = x + dx;
                if (xx < 0 || xx >= 640) continue;
                const uint8_t *c = pcx->rgb[(size_t)dy * pcx->w + dx];
                out[(size_t)yy * 640 + xx] = 0xff000000u | ((uint32_t)c[0] << 16) | ((uint32_t)c[1] << 8) | c[2];
            }
        }
    }
}

static void draw_el(shell *s, uint32_t *out, const element *e)
{
    const uint8_t (*pal)[3] = (const uint8_t (*)[3])s->pal;
    if (e->is_pcx) draw_pcx(s, out, &e->pcx, e->x, e->y, 0, 0);
    else if (e->shp.px) blit_idx(out, pal, e->shp.px, e->shp.mask, e->shp.w, e->shp.h, e->x + e->shp.x0, e->y + e->shp.y0, 0, 0);
}

static int has_state(const layer *l, const char *stem, int kind)
{
    for (int i = 0; i < l->nel; i++) if (l->el[i].kind == kind && !strcmp(l->el[i].stem, stem)) return 1;
    return 0;
}

/* pass 0 everything, 1 the pictures only, 2 the buttons only */
static void draw_layer(shell *s, uint32_t *out, const layer *l, const char *hover, int pass)
{
    for (int i = 0; i < l->nel; i++) {
        const element *e = &l->el[i];
        if (e->kind == 5) { if (pass != 2) draw_el(s, out, e); continue; }
        if (pass == 1) continue;
        if (e->kind < 1 || e->kind > 4 || !e->stem[0] || is_hidden(s, e->stem)) continue;
        /* a button: the state that applies, else its rest picture (a list's panel has only that) */
        int state = 2;
        if (is_disabled(s, e->stem) && has_state(l, e->stem, 1)) state = 1;
        else if (s->pressed[0] && !strcmp(s->pressed, e->stem) && hover && !strcmp(hover, e->stem)) state = 4;
        else if (s->g_cat[0] && !strcmp(s->g_cat, e->stem) && !strcmp(shell_screen(s), "B07UNDER")) state = 4;
        else if (hover && !strcmp(hover, e->stem)) state = 3;
        if (!has_state(l, e->stem, state)) state = 2;
        if (e->kind == state) draw_el(s, out, e);
    }
}

/* text from (x, y) on, clipped to a rectangle (FUN_10033e32: FUN_10032e5f with the start inside the rectangle) */
static void text_at(shell *s, uint32_t *out, int fi, uint8_t colour, int x, int y, int cx0, int cy0, int cx1, int cy1,
                    const char *str)
{
    const hg_font *f = font(s, fi);
    if (!f) return;
    if (y > cy1) return;
    char *buf = malloc(strlen(str) + 1000 + 1);
    if (!buf) return;
    size_t n = strlen(str), cap = n + 1000;
    memcpy(buf, str, n + 1);
    char *p = buf, *end = buf + n;
    int width = cx1 - cx0 + 1, height = cy1 - cy0 + 1, yy = y - cy0, x0 = x - cx0;
    while (p < end && yy < height) {
        char *line = p;
        int xx = x0;
        while (p < end && *p != '\n') {
            if (*p == '\t') {
                *p = '{';
                int k = 9 - xx % 10;
                if (end + k > buf + cap) k = 0;
                memmove(p + 1 + k, p + 1, (size_t)(end - p));
                memset(p + 1, '{', (size_t)k);
                end += k;
                xx += (k + 1) * glyph_w(f, '{');
                p += k;
            } else xx += glyph_w(f, (unsigned char)*p);
            if (xx > width) break;
            p++;
        }
        if (p < end) {
            if (*p == '\n') *p = 0;
            else {
                char *q = p;
                while (q >= line && *q != ' ' && *q != '\t' && *q != '-') q--;
                if (q < line) *p = 0;
                else { *q = 0; p = q; }
            }
        }
        if (*line) draw_string(s, out, f, colour, cx0 + x0, cy0 + yy, cx0, cy0, cx1, cy1, line);
        yy += f->height;
        p++;
    }
    free(buf);
}

/* the wrapped height of a string in a width (FUN_10034645): lines x the font's height, counting a line break where
 * the width is passed (carrying the current word, unless it is wider than the width) or at '\n' / '\r' */
static int text_height(shell *s, int fi, int width, const char *str)
{
    const hg_font *f = font(s, fi);
    if (!f) return 0;
    int lines = 1, x = 0, word = 0;
    for (const unsigned char *p = (const unsigned char *)str; *p; p++) {
        int w = *p == '\t' ? 10 - x % 10 : glyph_w(f, *p);
        if (*p == ' ' || *p == '\n' || *p == '\t' || *p == '\r' || *p == '-') word = 0;
        else word += w;
        x += w;
        if (width < x || *p == '\n' || *p == '\r') {
            if (width < word) word = 0;
            x = word;
            lines++;
        }
    }
    return lines * f->height;
}

/* right-aligned text in a rectangle (FUN_10033284): lines break as text_left's; each starts at x1 + 1 minus the
 * width up to the character that overflowed */
static void text_right(shell *s, uint32_t *out, int fi, uint8_t colour, int x0, int y0, int x1, int y1, const char *str)
{
    const hg_font *f = font(s, fi);
    if (!f || !str) return;
    int width = x1 - x0 + 1, lw = text_width(s, fi, str);
    if (lw <= width && !strchr(str, '\n')) { draw_string(s, out, f, colour, x1 + 1 - lw, y0, x0, y0, x1, y1, str); return; }
    text_left(s, out, fi, colour, x0, y0, x1, y1, str);
}

/* the debriefing's score list (HGSHELL FUN_100b9a09 at (29, 95)-(321, 309), font 9, colour 0xfe; drawn by 0x100b9fad):
 * its columns (B06 builder FUN_1013ee54: 0x101e1426 / 0x101e144f / 0x101e1478, from the control's corner) x 0 - 20
 * "-", 21 - 241 the objective's text, 220 - 284 its points, right-aligned. "Complete" then "Incomplete" (with "In
 * Progress", never filled, first): a heading in the full width as tall as its first item's text (wrapped in 220,
 * FUN_100b9d6a), the items each as tall as their text, half a line after each group; then Mission Bonus, Kill Bonus,
 * Death Penalty, Mission Total and Career Total a line each, labels in 0 - 241, points in 220 - 284; only when the
 * list has items (FUN_10026e5a) */
static void draw_score(shell *s, uint32_t *out, const debrief_list *l)
{
    const hg_font *f = font(s, 9);
    if (!f || !l->valid) return;
    const int x0 = 29, y0 = 95, x1 = 321, y1 = 309, rowh = f->height;
    const int c0a = x0, c0b = x0 + 20, c1a = x0 + 21, c1b = x0 + 241, c2a = x0 + 220, c2b = x0 + 284;
    static const char *const head[3] = {"In Progress", "Complete", "Incomplete"};
    static const int order[3] = {0, 2, 1};
    int y = y0;
    char num[16];
    for (int g = 0; g < 3; g++) {
        int any = 0;
        for (int i = 0; i < l->n; i++) {
            if (l->item[i].cat != order[g]) continue;
            int h = text_height(s, 9, c1b - c1a, l->item[i].text);
            if (!any) { text_left(s, out, 9, 0xfe, x0, y, x1, y + h, head[g]); y += h; any = 1; }
            text_left(s, out, 9, 0xfe, c0a, y, c0b, y + h, "-");
            text_left(s, out, 9, 0xfe, c1a, y, c1b, y + h, l->item[i].text);
            snprintf(num, sizeof num, "%d", l->item[i].value);
            text_right(s, out, 9, 0xfe, c2a, y, c2b, y + h, num);
            y += h;
        }
        if (any) y += rowh / 2;
    }
    if (l->n <= 0) return;
    const char *lab[5] = {"Mission Bonus", "Kill Bonus", "Death Penalty", "Mission Total", "Career Total"};
    int val[5] = {l->bonus, l->kill_bonus, l->death_penalty, l->total, l->career};
    for (int k = 0; k < 5; k++, y += rowh) {
        text_left(s, out, 9, 0xfe, c0a, y, c1b, y + rowh, lab[k]);
        snprintf(num, sizeof num, "%d", val[k]);
        text_right(s, out, 9, 0xfe, c2a, y, c2b, y + rowh, num);
    }
    (void)y1;
}

/* FUN_1000364b: the selected item in the selection bar, centred in its height; the items before it upward from
 * the bar's top, the items after it downward from its bottom, all clipped to the inner area */
static int list_line_height(shell *s, const shell_list *l, int i)
{
    if (l->cx1[0]) return text_height(s, 9, l->ix1 - l->ix0 + 1, "");
    return text_height(s, 9, l->ix1 - l->ix0 + 1, l->item[i]);
}

static void draw_list_line(shell *s, uint32_t *out, const shell_list *l, const hg_font *f, int i, int x, int y)
{
    if (!l->cx1[0]) {
        text_at(s, out, 9, 0xfe, x, y, l->ix0, l->iy0, l->ix1, l->iy1, l->item[i]);
        return;
    }
    const char *next = l->item[i];
    for (int col = 0; col < 3 && next; col++) {
        char cell[96];
        const char *tab = strchr(next, '\t');
        size_t len = tab ? (size_t)(tab - next) : strlen(next);
        if (len >= sizeof cell) len = sizeof cell - 1;
        memcpy(cell, next, len);
        cell[len] = 0;
        int start = l->cx0[col];
        if (col) {
            int w = 0;
            for (size_t j = 0; j < len; j++) w += glyph_w(f, (unsigned char)cell[j]);
            int gap = l->cx1[col] + 1 - start - w;
            if (gap > 0) start += gap / 2;
        }
        draw_string(s, out, f, 0xfe, start, y, l->cx0[col], l->iy0, l->cx1[col], l->iy1, cell);
        next = tab ? tab + 1 : NULL;
    }
}

static void draw_list(shell *s, uint32_t *out, const shell_list *l)
{
    if (l->sel < 0 || l->sel >= l->n) return;
    const hg_font *f = font(s, 9);
    if (!f) return;
    int barh = l->by1 - l->by0 + 1, h = list_line_height(s, l, l->sel);
    draw_list_line(s, out, l, f, l->sel, l->bx0, l->by0 + (barh - h) / 2);
    int y = l->by0;
    for (int i = l->sel - 1; i >= 0 && l->iy0 < y; i--) {
        y -= list_line_height(s, l, i);
        draw_list_line(s, out, l, f, i, l->ix0, y);
    }
    y = l->by1;
    for (int i = l->sel + 1; i < l->n && y < l->iy1; i++) {
        draw_list_line(s, out, l, f, i, l->ix0, y);
        y += list_line_height(s, l, i);
    }
}

int shell_list_pick(shell *s, const char *name, int x, int y)
{
    const shell_list *l = list_of(s, name);
    if (!l || l->layer != s->nlay || l->sel < 0 || x < l->ix0 || x > l->ix1 || y < l->iy0 || y > l->iy1)
        return -1;
    if (y >= l->by0 && y <= l->by1) return l->sel;
    if (y < l->by0) {
        int line = l->by0;
        for (int i = l->sel - 1; i >= 0 && line > l->iy0; i--) {
            line -= list_line_height(s, l, i);
            if (y >= line) return i;
        }
    } else {
        int line = l->by1;
        for (int i = l->sel + 1; i < l->n && line <= l->iy1; i++) {
            line += list_line_height(s, l, i);
            if (y < line) return i;
        }
    }
    return -1;
}

void shell_set_spinner(shell *s, const char *stem, const char *text)
{
    int i = 0;
    while (i < s->nspin && strcmp(s->spin[i].stem, stem)) i++;
    if (i == s->nspin) {
        if (s->nspin >= 16) return;
        s->nspin++;
        snprintf(s->spin[i].stem, sizeof s->spin[i].stem, "%s", stem);
    }
    snprintf(s->spin[i].text, sizeof s->spin[i].text, "%s", text ? text : "");
}

void shell_set_credits(shell *s, const char *text, int dy)
{
    s->credits = text;
    s->credits_dy = dy;
}

void shell_set_barracks(shell *s, const shell_barracks *b)
{
    if (!b) { free(s->bar); s->bar = NULL; return; }
    if (!s->bar) s->bar = malloc(sizeof *s->bar);
    if (s->bar) *s->bar = *b;
}

/* a picture record drawn at (x, y) as FUN_10030af3 draws it (the rectangle's corner; a shape at its box) */
static void draw_rec(shell *s, uint32_t *out, int rec, int x, int y)
{
    if (rec < 0 || rec >= SHELL_PICTURES) return;
    int i = 0;
    while (i < s->npic && s->pic[i].rec != rec) i++;
    if (i == s->npic) {
        if (s->npic >= 48) return;
        memset(&s->pic[i], 0, sizeof s->pic[i]);
        s->pic[i].rec = rec;
        s->npic++;
        const shell_picture *p = &shell_pictures[rec];
        if (!strcmp(p->ext, "PCX")) { s->pic[i].is_pcx = 1; load_pcx(s->a, p->name, &s->pic[i].pcx); }
        else {
            size_t len;
            uint8_t *d = hga_load(s->a, p->name, p->ext, &len, NULL);
            if (d) shp_parse(d, len, 0, &s->pic[i].shp);
            free(d);
        }
    }
    if (s->pic[i].is_pcx) draw_pcx(s, out, &s->pic[i].pcx, x, y, 0, 0);
    else draw_shape(s, out, &s->pic[i].shp, x, y);
}

/* the other modes' screens: training (B16, FUN_10147d38) and its debriefing (B17, FUN_10148c3b) */
static void draw_briefing_scene(shell *s, uint32_t *out, const char *background, int x, int y)
{
    draw_rec(s, out, find_rec(background), x, y);
    const float place[3] = {0, 0, 0};
    uint64_t ms = s->now >= s->brief_started ? s->now - s->brief_started : 0;
    float turn = (float)(ms % 7200u) * 0.05f;
    modelview_draw(s->brief_scene, out, (const uint8_t (*)[3])s->pal, x, y, x + 270, y + 269, place, turn);
}

static void draw_modes(shell *s, uint32_t *out, const char *scr)
{
    if ((!strcmp(scr, "B46UNDER") || !strcmp(scr, "B47UNDER")) && s->lobby_has_gear) {
        modelview_draw(s->lobby_gear, out, (const uint8_t (*)[3])s->pal, 471, 172, 623, 301,
                       s->lobby_gear_pos, (float)(s->now % 6000u) * 0.06f);
    } else if (!strcmp(scr, "B16UNDER")) {
        /* the front-line map in (341, 61)-(611, 330) under B16MAPOV (FUN_1008994f with B16_BASE / B16NORTH /
         * B16SOUTH, the record 0x101e3df3); the briefing's summary in B16BRIEF's (33, 228)-(296, 358), font 9, colour
         * 0xfe (FUN_10072e2f, the record 0x101e3bde) */
        if (s->brief_ready) draw_briefing_scene(s, out, "B16MAPBK", 341, 61);
        else draw_map(s, out, &s->map16, "B16_BASE", "B16NORTH", "B16SOUTH", 341, 61);
        if (!s->mapov16_tried) {
            s->mapov16_tried = 1;
            size_t len;
            uint8_t *d = hga_load(s->a, "B16MAPOV", "SHP", &len, NULL);
            if (d) shp_parse(d, len, 0, &s->mapov16);
            free(d);
        }
        draw_shape(s, out, &s->mapov16, 341, 61);
        if (s->has_brf) text_left(s, out, 9, 0xfe, 33, 228, 296, 358, s->brf.summary);
    } else if (!strcmp(scr, "B17UNDER") && s->has_brf && s->outcome >= 0) {
        /* FUN_100e2610 with B17STTUS (56, 47)-(293, 68), B17STATS (28, 344)-(320, 420), B17AFTER (360, 53)-(612, 416)
         * (0x101e3f3b / 64 / 8d), font 9, colour 0xfe, as B06's; the score list FUN_100b9a09 at B06OBJCT
         * (29, 95)-(321, 309) */
        int k = s->outcome == 2 ? 0 : 1;
        if (s->brf.ndebrief > k) {
            text_center(s, out, 9, 0xfe, 56, 47, 293, 68, s->brf.debrief[k].title);
            text_left(s, out, 9, 0xfe, 360, 53, 612, 416, s->brf.debrief[k].text);
        }
        if (s->objtext[0]) text_left(s, out, 9, 0xfe, 29, 95, 321, 309, s->objtext);
        if (s->stats[0]) text_left(s, out, 9, 0xfe, 28, 344, 320, 420, s->stats);
    } else if (!strcmp(scr, "B01UNDER") && s->tour_unit >= 0 && s->tour_unit < BARRACKS_UNITS) {
        int unit = s->tour_unit;
        draw_rec(s, out, 0x5e + unit, 353, 260);
        char info[400];
        snprintf(info, sizeof info, "%s\n\nRequirements: %s\nPerks: %s",
                 barracks_unit_name(unit), barracks_unit_requirement(unit), barracks_unit_perk(unit));
        text_left(s, out, 7, 0xfe, 322, 250, 601, 405, info);
    } else if (!strcmp(scr, "B04UNDER")) {
        /* 0x1013b908: B04's front-line map. 0x100ec76e draws the eight campaign points. */
        draw_map(s, out, &s->map4, "B04_BASE", "B04NORTH", "B04SOUTH", 325, 46);
        draw_rec(s, out, find_rec("B04MAPOV"), 325, 46);
        for (int k = 0; k < 8; k++) {
            char points[16];
            snprintf(points, sizeof points, "%d", (int)s->tour_points[k]);
            int x = k < 4 ? 214 : 279, y = 382 + (k % 4) * 16;
            text_center(s, out, 9, 0xfe, x, y, x + 42, y + 13, points);
        }
    } else if (!strcmp(scr, "B64UNDER") || !strcmp(scr, "B65UNDER")) {
        /* the spinners (FUN_100122e5, drawn by 0x10012c4d): the current item centred (FUN_10033a59) in the spinner's
         * inner rectangle (its "INR" child, relative to its "SPN" picture), moved down by (height - the font's) / 2;
         * font 9, colour 0xfe */
        const hg_font *f = font(s, 9);
        for (int i = 0; f && i < s->nspin; i++) {
            char n[24];
            snprintf(n, sizeof n, "%sSPN", s->spin[i].stem);
            int r = find_rec(n);
            int in = r >= 0 ? find_child(r, "INR") : -1;
            if (in < 0) continue;
            const shell_picture *pr = &shell_pictures[r], *pi = &shell_pictures[in];
            int x0 = pr->x0 + pi->x0, y0 = pr->y0 + pi->y0, x1 = pr->x0 + pi->x1, y1 = pr->y0 + pi->y1;
            int off = ((y1 - y0) - f->height) / 2;
            text_center(s, out, 9, 0xfe, x0, y0 + off, x1, y1, s->spin[i].text);
        }
    } else if (!strcmp(scr, "B67UNDER") && s->credits) {
        /* the credits (FUN_10169569: FUN_10010ac0 at B67_TEXT (140, 30), inner (0, 0)-(360, 449), font 9, colour
         * 0xfe): the text starts under the inner area (0x10010bd9) and a 20 ms timer moves it 2 up (0x10010c88);
         * each line centred (FUN_1003420a) */
        const hg_font *f = font(s, 9);
        if (f) {
            int y = 30 + 449 - s->credits_dy;
            const char *p = s->credits;
            while (*p) {
                const char *e = strchr(p, '\n');
                size_t n = e ? (size_t)(e - p) : strlen(p);
                char line[128];
                snprintf(line, sizeof line, "%.*s", (int)(n < 127 ? n : 127), p);
                if (y + f->height > 30 && y < 30 + 449) text_center(s, out, 9, 0xfe, 140, y, 500, y + f->height, line);
                y += f->height;
                p += n;
                if (*p) p++;
            }
        }
    } else if (!strcmp(scr, "B03UNDER") && s->bar) {
        /* the barracks (FUN_1013ae22, src/barracks.h) */
        const shell_barracks *b = s->bar;
        if (b->rank_pic >= 0) draw_rec(s, out, b->rank_pic, 42, 141);
        draw_rec(s, out, 0x4b, 42, 239);
        for (int i = 0; i < b->nmedal; i++) {
            const shell_picture *pr = &shell_pictures[b->medal_pic[i] + 1], *pt = &shell_pictures[b->medal_pic[i] + 2];
            draw_rec(s, out, b->medal_pic[i], pr->x0, pr->y0);
            char n[16];
            snprintf(n, sizeof n, "%d", b->medal_n[i]);
            text_left(s, out, 9, 0xfe, pt->x0, pt->y0, pt->x1 > pt->x0 ? pt->x1 : pt->x0 + 40, pt->y1 > pt->y0 ? pt->y1 : pt->y0 + 20, n);
        }
        draw_rec(s, out, 0x4d, 322, 46);
        text_left(s, out, 9, 0xfe, 322, 46, 617, 194, b->ai);
        text_left(s, out, 9, 0xfe, 26, 54, 286, 219, b->stats);
        /* the unit list (FUN_1000f034): its background B03ULIST, the item's insignia at (7, 0) and its text in
         * (7, 0)-(227, 140), font 7 */
        draw_rec(s, out, 0x53, 328, 230);
        if (b->unit_sel >= 0 && b->unit_sel < b->nunit) {
            draw_rec(s, out, b->unit_pic[b->unit_sel], 328 + 7, 230);
            text_left(s, out, 7, 0xfe, 328 + 7, 230, 328 + 227, 230 + 140, b->unit_text[b->unit_sel]);
        }
    }
}

static void draw_text_boxes(shell *s, uint32_t *out, int layer)
{
    for (int i = 0; i < SHELL_TBOXES; i++)
        if (s->tbox[i].layer == layer)
            text_left(s, out, 9, 0xfe, s->tbox[i].x0, s->tbox[i].y0, s->tbox[i].x1, s->tbox[i].y1, s->tbox[i].text);
}

enum {
    DISPLAY_LEFT = 144, DISPLAY_RIGHT = 265, DISPLAY_TOP = 382,
    DISPLAY_ROW = DISPLAY_MENU_COUNT > DISPLAY_GPU_OPTION ? 23 : 26,
    DISPLAY_BOX = DISPLAY_ROW - 4
};

void shell_display_set(shell *s, unsigned settings) { s->display = settings; }

int shell_display_hit(int x, int y)
{
    int offset = y - DISPLAY_TOP;
    if (x < DISPLAY_LEFT || x > DISPLAY_RIGHT || offset < 0 || offset % DISPLAY_ROW >= DISPLAY_BOX) return -1;
    int row = offset / DISPLAY_ROW;
    if (DISPLAY_RESOLUTION_OPTION + row >= DISPLAY_MENU_COUNT) return -1;
    return row * 2 + (x >= (DISPLAY_LEFT + DISPLAY_RIGHT) / 2);
}

static void draw_display_options(shell *s, uint32_t *out)
{
    int hover = shell_display_hit(s->mx, s->my);
    for (int option = DISPLAY_RESOLUTION_OPTION; option < DISPLAY_MENU_COUNT; option++) {
        int row = option - DISPLAY_RESOLUTION_OPTION;
        int y = DISPLAY_TOP + row * DISPLAY_ROW;
        int middle = (DISPLAY_LEFT + DISPLAY_RIGHT) / 2;
        for (int dy = 0; dy < DISPLAY_BOX; dy++)
            for (int x = DISPLAY_LEFT; x <= DISPLAY_RIGHT; x++) {
                bool border = x == DISPLAY_LEFT || x == DISPLAY_RIGHT || dy == 0 || dy == DISPLAY_BOX - 1;
                int button = row * 2 + (x >= middle);
                out[(y + dy) * 640 + x] = border ? 0xff314e6bu : button == hover ? 0xff214369u : 0xff152b47u;
            }
        const char *label = option == DISPLAY_RESOLUTION_OPTION ? "Resolution" : display_label(option);
        text_left(s, out, 9, 0xfe, 26, y + 4, DISPLAY_LEFT - 3, y + DISPLAY_BOX - 1, label);
        text_center(s, out, 9, 0xfe, DISPLAY_LEFT + 16, y + 4, DISPLAY_RIGHT - 16, y + DISPLAY_BOX - 1,
                    display_choice(s->display, option));
        for (int j = -5; j <= 5; j++) {
            int len = 6 - abs(j);
            for (int i = 0; i < len; i++) {
                out[(y + DISPLAY_BOX / 2 + j) * 640 + DISPLAY_LEFT + 13 - i] = 0xff76d3f6u;
                out[(y + DISPLAY_BOX / 2 + j) * 640 + DISPLAY_RIGHT - 13 + i] = 0xff76d3f6u;
            }
        }
    }
}

void shell_draw(shell *s, uint32_t *out)
{
    for (int i = 0; i < 640 * 480; i++) out[i] = 0xff000000u;
    if (!s->nlay) return;
    const char *hover = hit(s, s->mx, s->my);
    const char *scr = shell_screen(s);
    if (!strcmp(scr, "B07UNDER")) {
        /* the gear editor: its 3D view (a control of its own, FUN_100a6bb5, its rectangle 0x101e175a) between the
         * screen's pictures and the buttons over it (details, delete piece: drawn over the model in the original) */
        draw_layer(s, out, &s->lay[0], NULL, 1);
        if (s->g_view && s->g_gdf[0])
            modelview_draw(s->g_view, out, (const uint8_t (*)[3])s->pal, 233, 88, 469, 461, s->g_place, s->g_turn);
        draw_layer(s, out, &s->lay[0], s->nlay == 1 ? hover : NULL, 2);
    } else {
        draw_layer(s, out, &s->lay[0], s->nlay == 1 ? hover : NULL, 0);
    }
    draw_anims(s, out);
    draw_modes(s, out, scr);
    if (!strcmp(scr, "B05UNDER")) {
        /* the briefing (FUN_1013c185): the front-line map in (38, 191)-(308, 460) under its frame B05MAPOV
         * (FUN_1008994f, FUN_10089b18); the mission summary in DEVDDEUT (font 9), colour 0xfe, in (353, 195)-(619, 365)
         * (FUN_10072e2f, FUN_10072c27) */
        if (s->brief_ready) draw_briefing_scene(s, out, "B05MAPBK", 38, 191);
        else {
            draw_map(s, out, &s->map5, "B05_BASE", "B05NORTH", "B05SOUTH", 38, 191);
            draw_front_pin(s, out, &s->map5, 38, 191);
        }
        if (!s->mapov_tried) {
            s->mapov_tried = 1;
            size_t len;
            uint8_t *d = hga_load(s->a, "B05MAPOV", "SHP", &len, NULL);
            if (d) shp_parse(d, len, 0, &s->mapov);
            free(d);
        }
        draw_shape(s, out, &s->mapov, 38, 191);
        if (s->has_brf) text_left(s, out, 9, 0xfe, 353, 195, 619, 365, s->brf.summary);
        /* the squad panel (FUN_10076b6f lists at (22, 36) and (204, 36), FUN_1000f034 draws them): the pilot's
         * portrait (B05 picture 0x11d + k ..., src/squad.h) in (6, 4)-(138, 90) of the list, his name in DEVDDEUT
         * colour 0xfe from the text rectangle's corner (10, 4)-(131, 96). The gear lists (FUN_1009a07f) at
         * (13, 143)-(174, 167), (195, 142)-(355, 166) and the player's (379, 142)-(624, 166) */
        /* the player's gear (FUN_1008f28f's view at (383, 38)-(506, 127), FUN_1008f502): the model, then its weapons'
         * short names (0x101aff98 + id x 0xaa, through the language table 0x1018c0e5) for its equipment records of
         * types 5..10, from the rectangle's top left in font 9, colour 0xfe, a line each: the font's height, or the
         * rectangle's height / their count when they wouldn't fit. A gear above the game's level (its tech, +0xb8,
         * 0x1005bb6d, over +0xbc, 0x1011238e(0)) is drawn with ambient 5 and, instead of the names, "Your combat
         * priority is too low to use this gear." (0x1024db40) centred in the rectangle (FUN_10033a59), colour 0xfe,
         * or 7 while +0xc0 is set: B05's action 0x10094b70 on the launch button (409, 439)-(519, 476) toggles it on a
         * 400 ms timer (id 0x17) while the mouse is over the button and clears it when it leaves (0x10094d2e) */
        if (s->b_has) {
            if (s->b_dark) modelview_set_ambient(s->b_view, 5);
            modelview_draw(s->b_view, out, (const uint8_t (*)[3])s->pal, 383, 38, 506, 127, s->b_place, s->b_turn);
            if (s->b_dark) modelview_set_ambient(s->b_view, 45);
            const hg_font *bf = font(s, 9);
            if (s->b_dark) {
                int over = s->mx >= 409 && s->mx <= 519 && s->my >= 439 && s->my <= 476;
                if (!over) s->b_blink = 0;
                else if (!s->b_blink) s->b_blink = s->now ? s->now : 1;
                int on = over && ((s->now - s->b_blink) / 400) % 2 == 1;
                text_center(s, out, 9, on ? 7 : 0xfe, 383, 38, 506, 127, "Your combat priority is too low to use this gear.");
            } else if (bf && s->b_nweap > 0) {
                int lh = bf->height, h = 127 - 38 + 1;
                if (s->b_nweap * lh > h) lh = h / s->b_nweap;
                for (int i = 0, y = 38; i < s->b_nweap; i++, y += lh) text_left(s, out, 9, 0xfe, 383, y, 506, 127, s->b_weap[i]);
            }
        }
        static const int lx[2] = {22, 204}, gx0[3] = {13, 195, 379}, gy0[3] = {143, 142, 142}, gw[3] = {161, 160, 245};
        for (int i = 0; i < 2; i++) {
            int fp = s->sq_face[i];
            if (fp >= 0 && fp < SHELL_PICTURES) {
                if (s->sq_pcx_for[i] != fp + 1) {
                    if (s->sq_pcx_for[i]) pcx_free(&s->sq_pcx[i]);
                    s->sq_pcx_for[i] = load_pcx(s->a, shell_pictures[fp].name, &s->sq_pcx[i]) ? 0 : fp + 1;
                }
                if (s->sq_pcx_for[i] == fp + 1)
                    draw_pcx(s, out, &s->sq_pcx[i], lx[i] + 6, 40, 133, 87);
            }
            if (s->sq_name[i][0]) text_left(s, out, 9, 0xfe, lx[i] + 10, 40, lx[i] + 131, 132, s->sq_name[i]);
        }
        /* the gear lists (FUN_1009a07f, drawn by 0x1009b0ca): the current gear's name centred (FUN_10033a59) in the text
         * rectangle (the builder's (0, 0)-(w, 24) moved to the list: (13, 143)-(174, 167), (195, 142)-(355, 166),
         * (379, 142)-(624, 166)), from (its height - the font's) / 2 down; font 9, colour 0xfe */
        const hg_font *gf = font(s, 9);
        for (int i = 0; i < 3; i++)
            if (s->sq_gear[i][0] && gf) {
                int off = (24 - gf->height) / 2;
                text_center(s, out, 9, 0xfe, gx0[i], gy0[i] + off, gx0[i] + gw[i], gy0[i] + 24, s->sq_gear[i]);
            }
    } else if (!strcmp(scr, "B62UNDER")) {
        /* the situation (FUN_10162f23): the front-line map over the screen; the situation text in SERPDEUS (font 7),
         * colour 0xfe, in the BRF's rectangle of the screen; each marker's icon at its place and its label right of
         * the icon, bottom-aligned with it (FUN_100e962d, FUN_100e97ee) */
        draw_map(s, out, &s->map62, "B62_BASE", "B62NORTH", "B62SOUTH", 0, 0);
        draw_front_pin(s, out, &s->map62, 0, 0);
        if (s->has_brf) {
            const hg_brf *b = &s->brf;
            int W = 640, H = 480;
            text_left(s, out, 7, 0xfe, (int)(W * b->sit_rect[0]), (int)(H * b->sit_rect[1]), (int)(W * b->sit_rect[2]),
                      (int)(H * b->sit_rect[3]), b->situation);
            const hg_font *f = font(s, 7);
            for (int i = 0; i < b->nmarker; i++) {
                int px = (int)(W * b->marker[i].x), py = (int)(H * b->marker[i].y);
                hg_shape ic = {0};
                size_t len;
                uint8_t *d = hga_load(s->a, b->marker[i].icon, "SHP", &len, NULL);
                /* FUN_10034d31 (SHP: 0x10183ddb): frame 0's first dword, its high word the label's x offset and its
                 * low word the bottom's y offset (the frame's canvas width - 1 / height - 1, not its drawn box) */
                int dw = 0, dh = 0;
                if (d && len >= 12) {
                    uint32_t fo = rd_u32(d + 8);
                    if (fo + 4 <= len) { uint32_t f0 = rd_u32(d + fo); dw = (int)(f0 >> 16); dh = (int)(f0 & 0xffff); }
                }
                if (d) shp_parse(d, len, 0, &ic);
                free(d);
                /* 0x1003167f -> 0x1017f858: the frame drawn at the marker's point plus its box's x0 / y0 (the hot spot
                 * at the point) */
                draw_shape(s, out, &ic, px, py);
                shp_free(&ic);
                if (!f) continue;
                int tw = text_width(s, 7, b->marker[i].label);
                text_left(s, out, 7, 0xfe, px + dw + 1, py + dh - f->height, px + dw + 2 + tw, py + dh, b->marker[i].label);
            }
        }
    }
    if (!strcmp(scr, "B07UNDER")) {
        /* the gear editor's left list (FUN_100b2dac at B07BLIST (4, 79)): from (5, 0x19) to (0xce, 0x173) of it, each
         * item's picture in the column 5..0x65 and its text (DEVDDEUT, colour 0xfe) in 0x70..0xce, an item as tall as
         * its text or ((0x65 - 5) + 1) x 3 / 2 (+0x12d, FUN_100b327c). The text: the name and its statistics
         * (src/garage.c); the picture: src/garagepic.h */
        int y = GL_Y0;
        for (int i = 0; i < s->g_n && y <= GL_Y1; i++) {
            int h = item_h(s, s->g_item[i]);
            if (s->g_ids[i] >= 0) {
                if (!s->g_pics) s->g_pics = garagepic_open(s->a);
                garagepic_draw(s->g_pics, s->g_ids[i], out, (const uint8_t (*)[3])s->pal, 4 + 5, y, 4 + 0x65, y + h - 1,
                               4 + 5, GL_Y0, 4 + 0x65, GL_Y1);
            }
            text_left(s, out, 9, 0xfe, GL_X0, y, GL_X1, GL_Y1, s->g_item[i]);
            y += h;
        }
        /* the statistics panel (src/garagepanel.h): B07CPRTY's text in (501, 15)-(625, 28); B07WEAPS's list in its
         * inner window B07WINNR (501, 43)-(623, 141), an item as tall as its text (FUN_100cd18b), font 9 (+0xc0), its
         * colour by the weapon's option word's high half (FUN_100cd1fe); the text box (FUN_100140a7 at B07STATS,
         * font 9, colour 0xfe) in its rectangle +0x104 / +0x114 / +0x124, B07SINNR (501, 141)-(623, 255) for a
         * design, drawn as FUN_10032e5f (FUN_100142e5) */
        if (s->g_prty[0]) text_left(s, out, 9, 0xfe, 501, 15, 625, 28, s->g_prty);
        for (int i = 0, wy = 43; i < s->g_nweap && wy <= 141; i++) {
            text_left(s, out, 9, s->g_wcol[i], 501, wy, 623, 141, s->g_weap[i]);
            wy += text_height(s, 9, 623 - 501 + 1, s->g_weap[i]);
        }
        if (s->g_stats[0]) text_left(s, out, 9, 0xfe, 501, 141 + s->g_stats_offset, 623, 255, s->g_stats);
        const hg_font *f = font(s, 9);
        int off = f ? (11 - f->height) / 2 : 0;
        if (s->g_hp[0]) text_center(s, out, 9, 0xfe, 531, 225 + off, 593, 236, s->g_hp);
        if (s->g_type[0]) text_center(s, out, 9, 0xfe, 516, 242 + off, 607, 253, s->g_type);
        if (s->g_upper[0]) text_center(s, out, 9, 0xfe, 516, 292 + off, 607, 303, s->g_upper);
        if (s->g_thick[0]) text_center(s, out, 9, 0xfe, 531, 321 + off, 593, 332, s->g_thick);
        if (s->g_lower[0]) text_center(s, out, 9, 0xfe, 516, 350 + off, 607, 361, s->g_lower);
        /* the gear name selector (FUN_100a041c at B07GLIST): the name in its inner area (34, 4)-(183, 21) */
        if (s->g_gear[0]) text_center(s, out, 9, 0xfe, 241 + 34, 91 + 4, 241 + 183, 91 + 21, s->g_gear);
        if (s->g_detail_on) garage_draw_details(s, out);
    }
    if (!strcmp(scr, "B06UNDER") && s->has_brf && s->outcome >= 0) {
        /* the debriefing (FUN_100e2610 / FUN_100e27c9): the BRF's first debriefing on success (outcome 2), its second
         * otherwise; the title centred in (56, 47)-(293, 68), the text in (360, 53)-(612, 416), DEVDDEUT, colour
         * 0xfe. */
        const brf_debrief *d = &s->brf.debrief[s->outcome == 2 ? 0 : 1];
        if (s->brf.ndebrief > (s->outcome == 2 ? 0 : 1)) {
            text_center(s, out, 9, 0xfe, 56, 47, 293, 68, d->title);
        }
        char report[sizeof d->text + 512 + PILOT_COUNT * 24 + BARRACKS_UNITS * 48];
        size_t at = 0;
        if (s->score.medals) {
            snprintf(report, sizeof report, "Medals earned\n");
            at = strlen(report);
            for (int i = 0; i < 14; i++) {
                if (!(s->score.medals & (1u << i))) continue;
                snprintf(report + at, sizeof report - at, "%s\n", debrief_medal_name(i));
                at = strlen(report);
            }
            report[at++] = '\n';
        }
        if (s->score.abilities) {
            snprintf(report + at, sizeof report - at, "Pilot abilities earned\n");
            at = strlen(report);
            for (int i = 0; i < PILOT_COUNT; i++) {
                if (!(s->score.abilities & PILOT_BIT(i))) continue;
                snprintf(report + at, sizeof report - at, "%s\n", barracks_ability_name(i));
                at = strlen(report);
            }
            report[at++] = '\n';
        }
        if (s->score.units) {
            snprintf(report + at, sizeof report - at, "New units available in the Barracks\n");
            at = strlen(report);
            for (int i = 0; i < BARRACKS_UNITS; i++) {
                if (!(s->score.units & (1u << i))) continue;
                snprintf(report + at, sizeof report - at, "%s\n", barracks_unit_name(i));
                at = strlen(report);
            }
            report[at++] = '\n';
        }
        snprintf(report + at, sizeof report - at, "%s", s->brf.ndebrief > (s->outcome == 2 ? 0 : 1) ? d->text : "");
        text_left(s, out, 9, 0xfe, 360, 53, 612, 416, report);
        /* the statistics (FUN_100e27c9, at 0x100e3497): one text, "Vehicle Kills: " n "\n" "Hit Rate: " n "%" "\n"
         * "Hits Taken: " n "\n" "Squad-mate Kills: " n "\n" "Squad-mates Killed: " n (the separator the string at
         * 0x10254f90, "\n" in the running original), drawn as the debriefing text (FUN_10032e5f) in its control's
         * second rectangle, (28, 344)-(320, 420) (FUN_100e2610's +0x20), font 9 (+0x44), colour 0xfe (+0x4c).
         * The objectives' score list: draw_score (src/debrief.h); without one, the objectives' text, a line each. */
        if (s->score.valid) draw_score(s, out, &s->score);
        else if (s->objtext[0]) text_left(s, out, 9, 0xfe, 29, 95, 321, 309, s->objtext);
        if (s->stats[0]) text_left(s, out, 9, 0xfe, 28, 344, 320, 420, s->stats);
    }
    for (int i = 0; i < s->nlist; i++) if (s->list[i].layer == 1) draw_list(s, out, &s->list[i]);
    draw_text_boxes(s, out, 1);
    if (s->nlay > 1) {
        draw_layer(s, out, &s->lay[1], hover, 0);
        for (int i = 0; i < s->nlist; i++) if (s->list[i].layer == 2) draw_list(s, out, &s->list[i]);
        int unit = s->new_tour_unit;
        if (!strcmp(shell_popup_name(s), "B08UNDER") && unit >= 0 && unit < BARRACKS_UNITS)
            draw_rec(s, out, 0x5e + unit, 208, 188);
    }
    if (s->edit.on) {
        /* FUN_10013d9d: the text with '|' at the cursor */
        char t[80];
        snprintf(t, sizeof t, "%.*s|%s", s->edit.cursor, s->edit.text, s->edit.text + s->edit.cursor);
        text_left(s, out, 9, 0xfe, s->edit.x0, s->edit.y0, s->edit.x1, s->edit.y1, t);
    }
    if (s->box.on) text_left(s, out, 9, 0xfe, s->box.x0, s->box.y0, s->box.x1, s->box.y1, s->box.text);
    if (s->nlay == 1 && !strcmp(scr, "B64UNDER")) draw_display_options(s, out);
    if (s->nlay > 1) draw_text_boxes(s, out, 2);
    for (int i = 0; i < SHELL_AREAS; i++)
        if (s->area[i].on)
            text_left(s, out, 9, (uint8_t)s->area[i].colour, s->area[i].x0, s->area[i].y0, s->area[i].x1, s->area[i].y1,
                      s->area[i].text);
}
