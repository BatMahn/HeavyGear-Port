#include "options.h"

#include "bytes.h"
#include "fsutil.h"

#include <stdio.h>
#include <string.h>

static const char *const off_on[2] = {"Off", "On"};
static const char *const di_items[3] = {"Low", "Normal", "High"};
static const char *const ds_items[6] = {"Off", "Headphones", "Mono Speakers", "Quad Speakers", "Stereo Speakers",
                                        "Surround Speakers"};
static const char *const dy_items[2] = {"Software 640", "Direct3D"};
static const char *const stems[OPT_COUNT] = {"B64DI", "B64IN", "B64UA", "B64PA", "B64SH", "B64ML", "B64OT", "B64ST",
                                             "B64TF", "B64DS", "B64DY"};

const char *options_stem(int k)
{
    return k >= 0 && k < OPT_COUNT ? stems[k] : "";
}

int options_items(int k, const char *const **text)
{
    if (k == OPT_DI) { *text = di_items; return 3; }
    if (k == OPT_DS) { *text = ds_items; return 6; }
    if (k == OPT_DY) { *text = dy_items; return 2; }
    *text = off_on;
    return 2;
}

/* the hgsnd i32 a spinner sits in (0x100e3c57), -1 for the hgdif bytes */
static int snd_off(int k)
{
    switch (k) {
    case OPT_PA: return 0x28;
    case OPT_SH: return 0x30;
    case OPT_ML: return 0x2c;
    case OPT_OT: return 0x14;
    case OPT_ST: return 0x38;
    case OPT_TF: return 0x3c;
    case OPT_DS: return 0x40;
    default: return -1;
    }
}

void options_from_blocks(options *o)
{
    o->sel[OPT_DI] = o->dif[5] <= 2 ? o->dif[5] : 1;
    o->sel[OPT_IN] = o->dif[1] != 0;
    o->sel[OPT_UA] = o->dif[0] != 0;
    for (int k = OPT_PA; k <= OPT_DS; k++) {
        int v = o->snd.v[snd_off(k) / 4];
        o->sel[k] = k == OPT_DS ? (v >= 0 && v <= 5 ? v : 0) : v != 0;
    }
    o->sel[OPT_DY] = options_graphics_3d(o);
}

static int load_block(const char *dir, const char *name, uint8_t *dst, size_t n)
{
    char path[1200];
    memset(dst, 0, n);
    if (!dir || fs_find_ci(dir, name, path, sizeof path)) return -1;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    int ok = fread(dst, 1, n, f) == n;
    fclose(f);
    return ok ? 0 : -1;
}

static int save_block(const char *dir, const char *name, const uint8_t *src, size_t n)
{
    char path[1200];
    if (!dir || strlen(dir) + strlen(name) + 2 > sizeof path) return -1;
    if (fs_find_ci(dir, name, path, sizeof path)) fs_join(path, sizeof path, dir, name);
    return fs_write_atomic(path, src, n);
}

void audio_cfg_default(hg_sndcfg *c)
{
    /* Sound and brightness from HGSIM 0x10108c20. Use the port's rendering defaults on a fresh install. */
    static const int32_t def[27] = {0x10000, 0x10000, 0x10000, 0x10000, 11, 1, 1, 1, 1, 1, 1, 1, 0, 1, 1, 1, 0, 8,
                                    0x61736576, 0x2e303834, 0x006c6c64};   /* "vesa480.dll" */
    memcpy(c->v, def, sizeof c->v);
}

int audio_cfg_load(const char *game_dir, hg_sndcfg *c)
{
    uint8_t raw[0x6c];
    if (load_block(game_dir, "hgsnd.cfg", raw, sizeof raw)) {
        audio_cfg_default(c);
        return -1;
    }
    for (int i = 0; i < 27; i++) c->v[i] = rd_i32(raw + 4 * i);
    return 0;
}

int audio_cfg_save(const char *game_dir, const hg_sndcfg *c)
{
    uint8_t raw[0x6c];
    for (int i = 0; i < 27; i++) {
        uint32_t value = (uint32_t)c->v[i];
        for (int b = 0; b < 4; b++) raw[4 * i + b] = (uint8_t)(value >> (8 * b));
    }
    return save_block(game_dir, "hgsnd.cfg", raw, sizeof raw);
}

void options_load(options *o, const char *game_dir, int multiplayer)
{
    load_block(game_dir, multiplayer ? "hgnet.cfg" : "hgdif.cfg", o->dif, sizeof o->dif);
    if (multiplayer) {
        /* The original loader (0x10039602) disables invulnerability and selects High. */
        o->dif[1] = 0;
        o->dif[5] = 2;
    }
    audio_cfg_load(game_dir, &o->snd);
    options_from_blocks(o);
}

int options_save(options *o, const char *game_dir)
{
    /* The sim can have saved new levels or brightness since the shell opened its options. */
    load_block(game_dir, "hgdif.cfg", o->dif, sizeof o->dif);
    audio_cfg_load(game_dir, &o->snd);
    o->dif[5] = (uint8_t)o->sel[OPT_DI];
    o->dif[1] = (uint8_t)(o->sel[OPT_IN] != 0);
    o->dif[0] = (uint8_t)(o->sel[OPT_UA] != 0);
    for (int k = OPT_PA; k <= OPT_DS; k++) o->snd.v[snd_off(k) / 4] = o->sel[k];
    /* 0x100e3c57: the Graphics Type's item at +0x58, the renderer's name at +0x48 (mcga.dll only for item -1) */
    if (options_graphics_3d(o) != o->sel[OPT_DY]) {
        o->snd.v[0x58 / 4] = o->sel[OPT_DY] ? 0 : -2;
        o->snd.v[0x48 / 4] = 0x61736576;  /* "vesa480.dll" */
        o->snd.v[0x4c / 4] = 0x2e303834;
        o->snd.v[0x50 / 4] = 0x006c6c64;
        o->snd.v[0x54 / 4] = 0;
    }
    o->snd.v[0x18 / 4] = o->sel[OPT_OT] != 0;   /* OT goes to all three (0x100e3c57's local_78 / 74 / 58) */
    o->snd.v[0x34 / 4] = o->sel[OPT_OT] != 0;
    int a = save_block(game_dir, "hgdif.cfg", o->dif, sizeof o->dif);
    int b = audio_cfg_save(game_dir, &o->snd);
    return a || b ? -1 : 0;
}

int options_difficulty(const options *o)
{
    return o->dif[5] <= 2 ? o->dif[5] : 1;
}

float options_internal_scale(const options *o)
{
    static const float m[3] = {12.0f, 6.0f, 1.0f};
    return m[options_difficulty(o)];
}

int options_invulnerable(const options *o)
{
    return o->dif[1] != 0;
}

int options_unlimited_ammo(const options *o)
{
    return o->dif[0] != 0;
}

int options_graphics_3d(const options *o)
{
    return o->snd.v[0x58 / 4] >= 0;
}
