#include "radar.h"
#include "bytes.h"
#include "fsutil.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

/* the mode records (0x1011f568): +0x18 range, +0x20 the default, +0x24 min, +0x28 max */
static const int def_range[5] = {0, 200000, 200000, 0, 100000};
static const int min_range[5] = {0, 50000, 50000, 0, 30000};
static const int max_range[5] = {0, 400000, 400000, 0, 100000};
static const hg_hud_layout default_hud = {{1, 8, 9, 10, 0, 12, 13}, 1, 1, 1};

void radar_init(radar *r)
{
    memset(r, 0, sizeof *r);
    r->mode = 0;
    r->req = 1;
    r->hud = 1;
    r->layout = (hg_hud_layout){{0, 8, 9, 0, 0, 0, 0}, 1, 1, 1};
    memcpy(r->range, def_range, sizeof r->range);
}

int radar_range(const radar *r)
{
    return r->mode >= 0 && r->mode < 5 ? r->range[r->mode] : 0;
}

/* 0x1008920f */
static void request(radar *r, int m)
{
    if (r->mode == m && m >= 3) return;
    if (r->mode < 3 && m < 3) r->req = m;
    else if (r->mode < 3) r->req = 3;
    else { r->req = 5; r->before = m; }
}

void radar_hud_defaults(radar *r)
{
    r->layout = default_hud;
    request(r, r->layout.radar_mode);
}

int radar_toggle_hud(radar *r)
{
    if (r->mode == 4) return 0;   /* 0x1003b3ba case 0x2b */
    r->hud = (r->hud + 1) % 3;
    if (r->hud == 1) radar_hud_defaults(r);
    else if (r->hud == 2) {
        if (r->hud_saved) {
            r->layout = r->saved;
            request(r, r->layout.radar_mode);
        } else r->hud = 0;
    }
    return 1;
}

void radar_cycle_mfd(radar *r, int slot)
{
    if (slot >= 0 && slot < MFD_COUNT) r->layout.mfd[slot] = (r->layout.mfd[slot] + 1) % MFD_MODE_COUNT;
}

/* HGSIM 1.2 reads and writes ten little-endian dwords, with no file header. */
static int hud_path(const char *game, char path[2048])
{
    const char *file = "mercs.hud";
    if (strlen(game) + strlen(file) + 2 > 2048) return -1;
    if (fs_find_ci(game, file, path, 2048)) fs_join(path, 2048, game, file);
    return 0;
}

void radar_load_hud(radar *r, const char *game)
{
    r->hud_saved = 0;
    char path[2048];
    if (hud_path(game, path)) return;
    size_t size = 0;
    uint8_t *data = fs_read_all(path, &size);
    if (!data) return;
    hg_hud_layout saved = {0};
    if (size == (MFD_COUNT + 3) * 4) {
        bool valid = true;
        for (int i = 0; i < MFD_COUNT; i++) {
            uint32_t mode = rd_u32(data + i * 4);
            if (mode >= MFD_MODE_COUNT) valid = false;
            saved.mfd[i] = mode;
        }
        saved.weapons = rd_u32(data + MFD_COUNT * 4) != 0;
        saved.compass = rd_u32(data + (MFD_COUNT + 1) * 4) != 0;
        uint32_t mode = rd_u32(data + (MFD_COUNT + 2) * 4);
        if (valid && mode <= 2) {
            saved.radar_mode = mode;
            r->saved = saved;
            r->hud_saved = 1;
        }
    }
    free(data);
}

int radar_save_hud(radar *r, const char *game)
{
    char path[2048];
    if (hud_path(game, path)) return -1;
    hg_hud_layout saved = r->layout;
    saved.radar_mode = r->req < 3 ? r->req : r->mode < 3 ? r->mode : r->before;
    uint8_t data[(MFD_COUNT + 3) * 4] = {0};
    for (int i = 0; i < MFD_COUNT; i++) data[i * 4] = saved.mfd[i];
    data[MFD_COUNT * 4] = saved.weapons;
    data[(MFD_COUNT + 1) * 4] = saved.compass;
    data[(MFD_COUNT + 2) * 4] = saved.radar_mode;
    if (fs_write_atomic(path, data, sizeof data)) return -1;
    r->saved = saved;
    r->hud_saved = 1;
    if (r->mode != 4) r->hud = 2;
    return 0;
}

void radar_next_mode(radar *r)
{
    if (r->mode < 3 && r->req < 3) r->req = (r->req + 1) % 3;
}

void radar_zoom(radar *r, int dir, int option)
{
    int m = r->mode;
    if (m <= 0 || m >= 5 || m == 3 || !option || m == 4) return;   /* 0x100892a1 */
    if (dir == 0) r->range[m] = def_range[m];
    else if (dir == 1) {
        r->range[m] /= 2;
        if (r->range[m] < min_range[m]) r->range[m] = max_range[m];
    } else if (dir == 2) {
        r->range[m] <<= 1;
        if (max_range[m] < r->range[m]) r->range[m] = min_range[m];
    }
}

/* 0x10089262 */
static void map_off(radar *r)
{
    if (r->mode == 4 && r->req == 4) r->req = 5;
    else if (r->mode < 3 && r->req < 3) r->req = 3;
}

void radar_map_key(radar *r, int uplink, int started, int now)
{
    /* 0x1003b3ba case 0x4a: no uplink, the message (0x10056a61(2), only once the gear has run: 0x10148e28) */
    if (!uplink) { if (started) r->msg_until = now + 0x389; return; }
    map_off(r);
}

int radar_step(radar *r, int lost)
{
    int ev = 0;
    if (r->mode == 4 && lost) r->req = 5;
    if (r->mode == r->req) return 0;
    switch (r->req) {
    case 0: case 1: case 2:
        r->before = r->mode;
        r->mode = r->req;
        break;
    case 3:
        r->hud = 0;
        r->req = 4;
        ev = 3;
        break;
    case 4:
        r->before = r->mode;
        r->mode = 4;
        break;
    case 5:
        r->hud = 1;
        r->req = r->before;
        ev = 5;
        break;
    }
    return ev;
}
