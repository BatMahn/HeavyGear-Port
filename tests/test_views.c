/* the sim's analog controls (src/input.h), the radar / HUD state (src/radar.h) and the views' zoom (src/views.h) */
#include "../src/input.h"
#include "../src/radar.h"
#include "../src/units.h"
#include "../src/views.h"

#include <math.h>
#include <stdio.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void)
{
    static units squad;
    squad.n = 4;
    squad.u[0].group = 0; squad.u[0].slot = 1; squad.u[0].placed = 1;
    squad.u[1].group = 2; squad.u[1].slot = 2; squad.u[1].placed = 1;
    squad.u[2].group = 2; squad.u[2].slot = 1; squad.u[2].placed = 1;
    squad.u[3].group = 2; squad.u[3].player = 1; squad.u[3].placed = 1;
    CHECK(units_squad_mate(&squad, 3, 1) == 2, "F2 addresses slot 1 in the player's group");
    CHECK(units_squad_mate(&squad, 3, 2) == 1, "F3 addresses slot 2 regardless of unit order");
    squad.u[2].cb.dead = 1;
    CHECK(units_squad_mate(&squad, 3, 1) == -1, "F2 is unavailable after slot 1 is lost");
    CHECK(units_squad_mate(&squad, 3, 2) == 1, "F3 keeps its recipient after slot 1 is lost");
    squad.u[1].placed = 0;
    CHECK(units_squad_mate(&squad, 3, 2) == -1, "unplaced squad mate cannot receive orders");

    units_aimd aim = {0};
    float distance = 0;
    for (int tick = 0; tick <= 1000; tick++) distance = units_aim_dist(&aim, tick, -1);
    CHECK(distance == 50000, "the first shot into empty space aims ahead of the muzzle");
    CHECK(units_aim_dist(&aim, 1036, 100) == 2000, "close hits converge at the minimum range");
    CHECK(units_aim_dist(&aim, 1000, 12000) == 2000, "a clock correction cannot reverse the aim lag");
    CHECK(units_aim_dist(&aim, 1036, -1) == 12000, "a lost contact keeps the last sampled range");

    hg_axis ax[AX_COUNT];
    hg_axes_init(ax);
    /* zoom_factor rests at 1; held up (rate 6: 192 a tick of speed) it reaches 4, reset brings it back */
    CHECK(fabsf(hg_axis_value(&ax[AX_ZOOM]) - 1.0f) < 1e-4f, "zoom rest %g", hg_axis_value(&ax[AX_ZOOM]));
    float z = 0;
    for (int f = 0; f < 4; f++) z = hg_axis_step(&ax[AX_ZOOM], 10, 1, 0, 0);
    /* speeds 1920, 3840, 5760, 7680 add to 19200 of 0x20000 across 1..4 */
    float want = 1.0f + 3.0f * 19200.0f / 131072.0f;
    CHECK(fabsf(z - want) < 1e-3f, "zoom after 4 frames %g, want %g", z, want);
    for (int f = 0; f < 100; f++) z = hg_axis_step(&ax[AX_ZOOM], 10, 1, 0, 0);
    CHECK(fabsf(z - 4.0f) < 1e-4f, "zoom held %g", z);
    z = hg_axis_step(&ax[AX_ZOOM], 10, 0, 0, 1);
    CHECK(fabsf(z - 1.0f) < 1e-4f, "zoom reset %g", z);
    /* a _delta axis: its position doubles each frame and drops to 0 when released */
    float d = hg_axis_step(&ax[AX_TRACK_DIST], 1, 1, 0, 0);   /* (0 + 192) x 2 = 384 */
    CHECK(fabsf(d - 384.0f * 3600.0f / 65536.0f) < 1e-2f, "track distance delta %g", d);
    d = hg_axis_step(&ax[AX_TRACK_DIST], 1, 0, 0, 0);
    CHECK(d == 0.0f, "track distance released %g", d);

    radar r;
    radar_init(&r);
    CHECK(radar_step(&r, 0) == 0 && r.mode == 1, "radar starts in mode 1 (%d)", r.mode);
    radar_zoom(&r, 1, 0);
    CHECK(radar_range(&r) == 200000, "zoom without hgdif +9 changes nothing (%d)", radar_range(&r));
    radar_zoom(&r, 1, 1); radar_zoom(&r, 1, 1);
    CHECK(radar_range(&r) == 50000, "zoomed in twice %d", radar_range(&r));
    radar_zoom(&r, 1, 1);
    CHECK(radar_range(&r) == 400000, "zoom in past the minimum wraps to the maximum (%d)", radar_range(&r));
    radar_zoom(&r, 2, 1);
    CHECK(radar_range(&r) == 50000, "zoom out past the maximum wraps to the minimum (%d)", radar_range(&r));
    /* F8 without the uplink: the message; with it: into the map (3 then 4), the HUD off */
    radar_map_key(&r, 0, 1, 100);
    CHECK(r.msg_until == 100 + 0x389 && r.mode == 1, "no uplink: message till %d", r.msg_until);
    radar_map_key(&r, 1, 1, 100);
    CHECK(radar_step(&r, 0) == 3 && r.hud == 0, "into the map: step 3, HUD off");
    radar_step(&r, 0);
    CHECK(r.mode == 4, "map mode %d", r.mode);
    CHECK(!radar_toggle_hud(&r), "F11 is ignored on the map");
    radar_map_key(&r, 1, 1, 200);
    CHECK(radar_step(&r, 0) == 5 && r.hud == 1, "out of the map: step 5, HUD on");
    radar_step(&r, 0);
    CHECK(r.mode == 1, "back to mode %d", r.mode);
    /* F11: 1 -> 2 (nothing saved: 0) -> 1 */
    radar_toggle_hud(&r);
    CHECK(r.hud == 0, "F11 with no saved HUD turns it off (%d)", r.hud);
    radar_toggle_hud(&r);
    CHECK(r.hud == 1, "F11 again: on (%d)", r.hud);

    views v;
    views_init(&v, 0);
    CHECK(!views_zoom(&v, 1.0f), "no change at 1");
    CHECK(views_zoom(&v, 2.0f) && v.zoom == 2.0f, "the cockpit takes zoom_factor");
    v.view = VIEW_TRACK;
    views_zoom(&v, 3.0f);
    CHECK(v.zoom == 1.0f, "the track view keeps its own zoom (%g)", v.zoom);

    static combat_shots shots;
    const int missile_type = 27;   /* ATM */
    shots.shot[3] = (combat_shot){.active = 1, .owner = 0, .type = missile_type, .serial = 1};
    shots.shot[2] = (combat_shot){.active = 1, .owner = 5, .type = missile_type, .serial = 2};
    views_note_missiles(&v, &shots, 0);
    views_open_missile(&v, &shots);
    CHECK(v.view == VIEW_ORDINANCE && views_follow_missile(&v, &shots) == &shots.shot[3], "F10 follows the player's missile");
    shots.shot[1] = (combat_shot){.active = 1, .owner = 0, .type = missile_type, .serial = 3};
    views_note_missiles(&v, &shots, 0);
    views_open_missile(&v, &shots);
    CHECK(views_follow_missile(&v, &shots) == &shots.shot[3], "a later launch leaves the active camera on its shot");
    shots.shot[3].serial = 4;
    CHECK(!views_follow_missile(&v, &shots) && v.view == VIEW_TRACK, "a reused slot returns to the previous view");
    views_open_missile(&v, &shots);
    CHECK(views_follow_missile(&v, &shots) == &shots.shot[1], "F10 can open the missile launched during the previous view");
    shots.shot[1].active = 0;
    CHECK(!views_follow_missile(&v, &shots) && v.view == VIEW_TRACK, "impact ends the missile view");
    shots.shot[1].active = 1;
    shots.shot[1].serial = 5;
    views_open_missile(&v, &shots);
    CHECK(v.view == VIEW_TRACK, "a stale missile slot cannot reopen the view");

    camera projection = {.fov = 90};
    float base_x, base_y, wide_x, wide_y, aa_x, aa_y;
    CHECK(world_project(&projection, 640, 480, 100, 50, 200, &base_x, &base_y), "point inside the 4:3 view");
    CHECK(world_project(&projection, 854, 480, 100, 50, 200, &wide_x, &wide_y), "point inside the 16:9 view");
    CHECK(world_project(&projection, 1708, 960, 100, 50, 200, &aa_x, &aa_y), "point inside the supersampled view");
    CHECK(fabsf(wide_x - base_x - 107) < 0.001f && fabsf(wide_y - base_y) < 0.001f,
          "widescreen preserves framing inside its centre");
    CHECK(fabsf(aa_x - 2 * wide_x) < 0.001f && fabsf(aa_y - 2 * wide_y) < 0.001f,
          "supersampling preserves the scene projection");
    CHECK(!world_project(&projection, 640, 480, 220, 50, 200, &base_x, &base_y) &&
          world_project(&projection, 854, 480, 220, 50, 200, &wide_x, &wide_y), "wider views reveal the sides");
    projection.roll = 90;
    CHECK(world_project(&projection, 854, 480, 100, 50, 200, &wide_x, &wide_y) &&
          fabsf(wide_x - 507.0f) < 0.001f && fabsf(wide_y - 400.0f) < 0.001f, "roll around the wide viewport centre");

    CHECK(world_map_project(640, 480, 100000, 25000, 12500, &base_x, &base_y) &&
          fabsf(base_x - 480.0f) < 0.001f && fabsf(base_y - 160.0f) < 0.001f, "map range spans the 4:3 view");
    CHECK(world_map_project(854, 480, 100000, 25000, 12500, &wide_x, &wide_y) &&
          fabsf(wide_x - base_x - 107.0f) < 0.001f && fabsf(wide_y - base_y) < 0.001f,
          "widescreen shows more of the map at the same scale");
    CHECK(!world_map_project(640, 480, 100000, 60000, 0, &base_x, &base_y) &&
          world_map_project(854, 480, 100000, 60000, 0, &wide_x, &wide_y),
          "a contact east of the 4:3 map can appear on a wide map");

    uint32_t samples[] = {
        0xffff0000u, 0xff00ff00u, 0xffffffffu, 0xff000000u,
        0xff0000ffu, 0xff000000u, 0xffffffffu, 0xffffffffu
    };
    raster_target sample_view = {.w = 4, .h = 2, .color = samples};
    uint32_t pixels[2];
    raster_resolve_4x(&sample_view, pixels);
    CHECK(pixels[0] == 0xff404040u && pixels[1] == 0xffbfbfbfu, "supersampling averages each channel");

    uint32_t texels[] = {0xffff0000u, 0xff123456u, 0xff00ff00u, 0xff0000ffu, 0xff123456u, 0xff000000u};
    raster_texture texture = {.w = 3, .h = 2, .texels = texels};
    raster_target target;
    if (raster_init(&target, 4, 4)) return 1;
    raster_vertex a = {.iw = 1, .r = 1, .g = 1, .b = 1, .fog = 1}, b = a, c = a;
    b.x = 4;
    c.y = 4;
    target.bilinear = 1;
    raster_clear(&target, 0);
    raster_triangle(&target, &a, &b, &c, &texture, 0);
    CHECK(target.color[0] == 0xff404040u, "bilinear sampling wraps negative neighbours in both axes");
    target.bilinear = 0;
    a.u = b.u = c.u = -0.1f;
    raster_clear(&target, 0);
    raster_triangle(&target, &a, &b, &c, &texture, 0);
    CHECK(target.color[0] == 0xff00ff00u, "nearest sampling wraps a non-power-of-two width");

    uint32_t translucent = 0x80ff0000u;
    raster_texture effect = {.w = 1, .h = 1, .texels = &translucent};
    for (int filter = 0; filter <= 1; filter++) {
        target.bilinear = filter;
        translucent = 0x80ff0000u;
        raster_clear(&target, 0xff0000ffu);
        raster_triangle(&target, &a, &b, &c, &effect, 0);
        CHECK(target.color[0] == 0xff80007fu, "texel alpha with filtering %d", filter);
        translucent = 0;
        raster_clear(&target, 0xff0000ffu);
        raster_triangle(&target, &a, &b, &c, &effect, 0);
        CHECK(target.color[0] == 0xff0000ffu && target.depth[0] == 0, "zero alpha with filtering %d", filter);
    }

    const uint8_t palette[256][3] = {[5] = {45, 90, 135}};
    uint8_t index = 5;
    raster_texture xel = {.w = 1, .h = 1, .idx = &index};
    target.pal = palette;
    raster_clear(&target, 0);
    raster_triangle(&target, &a, &b, &c, &xel, 0);
    CHECK(target.color[0] == 0xff2d5a87u, "software textures can draw without a mission light table");
    index = 255;
    raster_clear(&target, 0);
    raster_triangle(&target, &a, &b, &c, &xel, 0);
    CHECK(target.color[0] == 0 && target.depth[0] == 0, "software color key without a mission light table");

    target.bilinear = 0;
    target.pal = NULL;
    a.u = c.u = 0;
    b.u = 1;
    a.iw = 100;
    raster_clear(&target, 0);
    raster_triangle(&target, &a, &b, &c, &texture, 0);
    CHECK(target.color[2] == texels[0], "perspective texture coordinates depend on depth");
    target.orthographic = 1;
    a.iw = -100;
    b.iw = c.iw = -200;
    raster_clear(&target, 0);
    raster_triangle(&target, &a, &b, &c, &texture, 0);
    CHECK(target.color[2] == texels[1] && target.depth[2] < -100, "overhead map textures use linear coordinates and signed depth");
    raster_free(&target);

    if (fails) { printf("test_views: %d failures\n", fails); return 1; }
    printf("test_views: ok\n");
    return 0;
}
