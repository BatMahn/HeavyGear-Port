/* the sim's analog controls (src/input.h), the radar / HUD state (src/radar.h) and the views' zoom (src/views.h) */
#include "../src/fsutil.h"
#include "../src/hud.h"
#include "../src/input.h"
#include "../src/radar.h"
#include "../src/units.h"
#include "../src/views.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void detonate_test_mine(void *ctx, int target, int mover)
{
    structures *st = ctx;
    CHECK(mover == 0 && target == 0, "mine reports the contacted structure and moving gear");
    st->s[target].dead = 1;
}

static void set_test_wreckage(void *ctx, int id, int on, float x, float y, float z, float age, int seq)
{
    world_set_effect(ctx, id, on, x, y, z, age, seq);
}

static void check_structure_wreck(world *w)
{
    const mission *m = world_mission(w);
    static structures st;
    static effects fx;
    effects_ops ops = {.ctx = w, .set = set_test_wreckage};
    structures_init(&st, w);
    effects_init(&fx, &ops, NULL, NULL);
    st.fx = &fx;
    for (int t = 0; t < st.n; t++) {
        int intact = st.s[t].obj, wreck = st.s[t].alt;
        if (intact < 0 || wreck < 0 || strcmp(m->obj[wreck].model, "oa1radio")) continue;
        float x, y, z, rs, rc, wx, wy, wz, wrs, wrc;
        CHECK(world_object_pose(w, st.s[t].inst, &x, &y, &z, &rs, &rc) == 0, "the mast is intact at launch");
        CHECK(world_object_pose(w, st.s[t].wreck, &wx, &wy, &wz, &wrs, &wrc) == 1, "the wreck starts hidden");
        CHECK(fabsf(wx - x) > 1000.0f, "stock uses an offset reference position for the wreck");
        CHECK(structures_damage(&st, w, t, st.s[t].hp, 0), "the radio mast can be destroyed");
        CHECK(world_object_pose(w, st.s[t].wreck, &wx, &wy, &wz, &wrs, &wrc) == 0, "destruction reveals the wreck");
        CHECK(wx == x && wy == y && wz == z && wrs == rs && wrc == rc, "wreck inherits the intact mast's pose");
        CHECK(fx.flying == 9, "all nine authored radio mast meshes launch, got %d", fx.flying);
        int piece = fx.part[0].h;
        CHECK(world_object_pose(w, piece, &wx, &wy, &wz, &wrs, &wrc) == 0, "a detached piece starts visible");
        CHECK(wx == x && wy == y && wz == z, "the pieces start at the wreck's position");
        effects_tick(&fx, 100);
        CHECK(world_object_pose(w, piece, &wx, &wy, &wz, &wrs, &wrc) == 0 &&
              (wx != x || wy != y || wz != z), "the piece moves after detachment");
        effects_tick(&fx, 1810);
        CHECK(world_object_pose(w, piece, &wx, &wy, &wz, &wrs, &wrc) == 1, "the detached piece expires");
        CHECK(world_object_pose(w, st.s[t].wreck, &wx, &wy, &wz, &wrs, &wrc) == 0 && wx == x && wz == z,
              "the base remains at the destruction site");
        return;
    }
    CHECK(0, "mission 1 contains the destructible radio mast");
}

static void check_scenery_contact(world *w)
{
    const mission *m = world_mission(w);
    for (int i = 0; i < m->nobj; i++) {
        const mission_obj *obj = &m->obj[i];
        if (obj->kind != 0 || strcmp(obj->model, "o_1tents") != 0) continue;
        int id = world_obj_instance(w, i);
        float lo[3], hi[3];
        if (world_object_bounds(w, id, lo, hi) != 0) continue;
        /* This corner beside the tent's peaked roof is inside the collision box. */
        float from[3] = {obj->x + hi[0] - 1.0f, obj->y + hi[1] - 1.0f, obj->z + lo[2] - 40.0f};
        float to[3] = {from[0], from[1], from[2] + 80.0f};
        float distance = 1.0f, normal[3];
        CHECK(!world_object_segment(w, id, from, to, &distance), "the shot ray passes beside the tent roof");
        CHECK(world_motion_ray(w, from, to, &distance, normal) == id &&
              fabsf(distance - 0.5f) < 0.001f && normal[2] == -1.0f,
              "the same ray meets the tent's movement box with the correct normal");
        return;
    }
    CHECK(0, "mission 1 contains an intact tent");
}

static void check_wind_turbine(world *w)
{
    const mission *m = world_mission(w);
    for (int i = 0; i < m->nobj; i++) {
        const mission_obj *obj = &m->obj[i];
        if (strcmp(obj->model, "o_1wndfa") != 0 || fabsf(obj->spin[2] - 90.0f / 905.0f) > 1e-6f) continue;
        float start[9];
        memcpy(start, obj->m, sizeof start);
        world_set_time(w, 900.0 * 0.005);
        float dot = start[0] * obj->m[0] + start[3] * obj->m[3] + start[6] * obj->m[6];
        CHECK(dot > 0, "the mission 1 rotor has not yet reached its first quarter turn");
        world_set_time(w, 905.0 * 0.005);
        dot = start[0] * obj->m[0] + start[3] * obj->m[3] + start[6] * obj->m[6];
        CHECK(fabsf(dot) < 0.007f, "the mission 1 rotor reaches a quarter turn in about 905 ticks");
        world_set_time(w, 909.0 * 0.005);
        float small_step = start[0] * obj->m[0] + start[3] * obj->m[3] + start[6] * obj->m[6];
        CHECK(fabsf((dot - small_step) - 0.006136f) < 0.00005f,
              "a four-tick rotor update uses the original sine-table increment");
        return;
    }
    CHECK(0, "mission 1 contains the first scripted wind turbine");
}

static int scene_model(const world *w, const char *model)
{
    const mission *m = world_mission(w);
    for (int i = 0; i < m->nobj; i++)
        if (m->obj[i].path && strcmp(m->obj[i].model, model) == 0) return world_obj_instance(w, i);
    return -1;
}

static void check_scene_paths(hg_archive *archive)
{
    char error[256];
    world *w = world_load(archive, "m18_scn1", error, sizeof error);
    CHECK(w, "path test opens mission 18: %s", w ? "" : error);
    if (w) {
        int ship = scene_model(w, "o_1bacch");
        float x, y, z, rs, rc;
        int shown = world_object_pose(w, ship, &x, &y, &z, &rs, &rc);
        CHECK(shown == 0 && x == -96430 && y == 45044 && z == 10980,
              "the landing ship starts at the first PTBL position");
        for (int tick = 1; tick <= 500; tick++) world_set_time(w, tick / 200.0);
        shown = world_object_pose(w, ship, &x, &y, &z, &rs, &rc);
        CHECK(shown == 0 && fabsf(x + 87463.0f) < 30.0f && fabsf(y - 42987.0f) < 15.0f && rs < -0.9f,
              "the landing ship descends and follows the original path bearing");
        world_free(w);
    }

    w = world_load(archive, "m21_scn1", error, sizeof error);
    CHECK(w, "path test opens mission 21: %s", w ? "" : error);
    if (w) {
        int cable = scene_model(w, "o_1cablg");
        float x, y, z, rs, rc;
        int shown = world_object_pose(w, cable, &x, &y, &z, &rs, &rc);
        CHECK(shown == 0, "mission 21 contains the scripted cable segment");
        if (shown == 0) {
            const float start_y = y;
            world_set_time(w, 14480 / 200.0);
            CHECK(world_object_pose(w, cable, &x, &y, &z, &rs, &rc) == 0 && y == start_y,
                  "the cable stays in place through its first path segment");
            for (int tick = 14485; tick <= 14660; tick += 5) world_set_time(w, tick / 200.0);
            CHECK(world_object_pose(w, cable, &x, &y, &z, &rs, &rc) == 0 && y < start_y - 300000.0f,
                  "mission 21 moves each cable segment out of the scene on its timer");
        }
        world_free(w);
    }
}

static void check_weapon_lighting(world *w)
{
    camera cam;
    world_start_camera(w, &cam);
    raster_target rt = {0};
    if (raster_init(&rt, 320, 240)) {
        CHECK(0, "allocate lighting test framebuffer");
    } else {
        static uint32_t base[320 * 240];
        float at[3] = {cam.x, cam.y, cam.z - 400};
        for (int sw = 0; sw <= 1; sw++) {
            CHECK(world_set_software(w, sw) == sw, "select graphics mode %d", sw);
            world_set_dynamic_lights(w, 0);
            world_draw(w, &rt, &cam);
            memcpy(base, rt.color, sizeof base);
            world_muzzle_flash(w, at, 36);
            world_draw(w, &rt, &cam);
            CHECK(!memcmp(base, rt.color, sizeof base), "multiple lights off, software=%d", sw);
            world_set_dynamic_lights(w, 1);
            world_muzzle_flash(w, at, 36);
            world_draw(w, &rt, &cam);
            int lit = 0;
            for (int j = 0; j < 320 * 240; j++) lit += (rt.color[j] & 0xffffff) > (base[j] & 0xffffff);
            CHECK(lit > 100, "muzzle lights nearby terrain, software=%d, lit=%d", sw, lit);
            world_lights_tick(w, 36);
            world_draw(w, &rt, &cam);
            CHECK(!memcmp(base, rt.color, sizeof base), "flash expires, software=%d", sw);
        }
        world_set_software(w, 0);
        raster_free(&rt);
    }
}

static void check_infrared(world *w)
{
    enum { WIDTH = 160, HEIGHT = 120 };
    raster_target view;
    CHECK(raster_init(&view, WIDTH, HEIGHT) == 0, "allocate a view for infrared");
    if (!view.color) return;
    camera eye = {.x = -26279, .y = 490, .z = 70642, .yaw = 180, .fov = 90};
    uint32_t normal[WIDTH * HEIGHT];
    world_draw(w, &view, &eye);
    memcpy(normal, view.color, sizeof normal);
    uint32_t fog = view.fog_rgb;

    world_infrared(w, 1, 181);
    world_draw(w, &view, &eye);
    int shaded = 0, fogged = 0;
    for (int i = 0; i < WIDTH * HEIGHT; i++) {
        if (view.depth[i] <= 0) continue;
        int red = normal[i] >> 16 & 255, ir_red = view.color[i] >> 16 & 255;
        if (red >= 96 && ir_red + 20 < red) shaded++;
        if (ir_red > red * 75 / 255 + 15) fogged++;
    }
    CHECK(shaded > 1000, "infrared tints nearby terrain before compositing");
    CHECK(view.fog_rgb == fog && fogged > 100, "distant terrain still blends with the original fog colour");
    int upper_blue = 0, lower_blue = 0;
    const int x0 = 68, x1 = 88;
    for (int x = x0; x < x1; x++) {
        upper_blue += view.color[HEIGHT / 3 * WIDTH + x] & 255;
        lower_blue += view.color[(HEIGHT / 2 - 3) * WIDTH + x] & 255;
    }
    CHECK(upper_blue > 95 * (x1 - x0) && lower_blue > upper_blue + 20 * (x1 - x0),
          "Direct3D infrared retains the sky fog and its stronger blend near the horizon");

    world_infrared(w, 0, 181);
    world_draw(w, &view, &eye);
    CHECK(memcmp(normal, view.color, sizeof normal) == 0, "turning off infrared restores the original view");

    world_set_options(w, 0, 1, 1);
    const uint8_t *ground = world_palette(w)[0xbf];
    CHECK(ground[0] == 97 && ground[1] == 121 && ground[2] == 146,
          "Textures Off selects the mission's untextured palette");
    size_t sample = (size_t)(HEIGHT * 3 / 4) * WIDTH + WIDTH / 2;
    world_draw(w, &view, &eye);
    uint32_t flat = view.color[sample];
    CHECK(view.depth[sample] > 0 && (flat >> 16 & 255) >= 88 && (flat >> 16 & 255) <= 100 &&
          (flat >> 8 & 255) >= 112 && (flat >> 8 & 255) <= 125 && (flat & 255) >= 136 && (flat & 255) <= 147,
          "untextured Direct3D ground uses the same palette ramp and light row as retail");
    world_infrared(w, 1, 181);
    world_draw(w, &view, &eye);
    uint32_t flat_ir = view.color[sample];
    CHECK(abs((int)(flat_ir >> 8 & 255) - (int)(flat >> 8 & 255)) <= 2 &&
          (flat_ir >> 16 & 255) < 40 && (flat_ir & 255) < 57,
          "untextured Direct3D infrared tints a stable material palette");
    world_infrared(w, 0, 181);
    world_set_software(w, 1);
    world_draw(w, &view, &eye);
    flat = view.color[sample];
    CHECK(view.depth[sample] > 0 && (flat >> 16 & 255) >= 90 && (flat >> 16 & 255) <= 103 &&
          (flat >> 8 & 255) >= 26 && (flat >> 8 & 255) <= 38 && (flat & 255) <= 12,
          "untextured Software ground uses its own light row in the same palette");

    world_set_options(w, 1, 1, 1);
    world_set_software(w, 0);
    world_draw(w, &view, &eye);
    CHECK(memcmp(normal, view.color, sizeof normal) == 0, "enabling textures restores the normal palette");
    raster_free(&view);
}

static void check_stock_mission_scenes(const char *game)
{
    char error[256];
    hg_archive *archive = hga_open(game, error, sizeof error);
    CHECK(archive, "takeoff test opens the game archive: %s", archive ? "" : error);
    if (!archive) return;
    world *w = world_load(archive, "m01_scn1", error, sizeof error);
    CHECK(w, "takeoff test opens mission 1: %s", w ? "" : error);
    if (w) {
        static units vehicles;
        static combat_shots shots;
        units_spawn(&vehicles, w, archive, 1);
        unit *orca = NULL;
        for (int i = 0; i < vehicles.n; i++) {
            unit *u = &vehicles.u[i];
            if (strcmp(u->gear, "v10orca2") == 0) orca = u;
            else u->remote = 1;
        }
        CHECK(orca && orca->placed, "mission 1 contains a landed Orca");
        if (orca && orca->placed) {
            orca->start_at = 2;
            float landed_y = orca->s.y;
            units_ai_tick(&vehicles, w, NULL, &shots);
            CHECK(orca->s.y == landed_y, "the Orca remains on the ground until its engine starts");
            units_ai_tick(&vehicles, w, NULL, &shots);
            float rise = orca->s.y - landed_y;
            CHECK(rise > 30 && rise < 45, "the first tick starts the climb gently, rose %.2f", rise);
            for (int i = 0; i < 100; i++) units_ai_tick(&vehicles, w, NULL, &shots);
            rise = orca->s.y - landed_y;
            CHECK(rise > 2300 && rise < 2500, "the Orca is partway to cruise altitude after half a second, rose %.2f", rise);
        }
        char path[4096];
        int loaded = world_set_skygnd(w, "gamedata/patch12/SKYGND.PAR");
        if (loaded && !fs_find_ci(game, "SKYGND.PAR", path, sizeof path)) loaded = world_set_skygnd(w, path);
        CHECK(loaded == 0, "load the original mission 1 sky and fog settings");
        if (!loaded) {
            check_weapon_lighting(w);
            check_infrared(w);
        }
        check_scenery_contact(w);
        check_structure_wreck(w);
        check_wind_turbine(w);
        world_free(w);
    }
    check_scene_paths(archive);
    hga_close(archive);
}

int main(int argc, char **argv)
{
    unit turret = {.gm = {.nparts = 1, .nrec = 1, .vclass = 4}, .s = {.heading = 90}};
    turret.gm.rec_parent[0] = -1;
    turret.gm.part[0] = (gearmodel_part){.z = 100, .rec = 0, .m = {1, 0, 0, 0, 1, 0, 0, 0, 1}};
    memcpy(turret.gm.rec_tag[0], "TRSO", 4);
    turret.s.twist.cur = 90;
    unit_basis basis;
    float pos[3], turn[9];
    units_pose_basis(&turret, &basis);
    units_part_pose(&turret, 0, &basis, pos, turn);
    CHECK(fabsf(pos[0]) < 0.001f && fabsf(pos[2] + 100.0f) < 0.001f &&
          fabsf(turn[0] + 1.0f) < 0.001f && fabsf(turn[8] + 1.0f) < 0.001f,
          "the shot and draw pose include both hull and turret yaw");

    /* Type 33 is the light laser and 24 is the unguided light rocket pod. */
    sim_gear sight = {.y = 245.0f, .heading = 179.0f, .twist.cur = 3.0f, .tilt.cur = -45.0f};
    float point[3] = {-348.995f, 10245.0f, -9993.91f};
    float yaw, elevation;
    float dist = sim_target_geometry(&sight, point, &yaw, &elevation);
    CHECK(fabsf(yaw - 3.0f) < 0.01f && fabsf(elevation) < 0.01f && fabsf(dist - 14142.135f) < 0.1f,
          "target offsets use the gear origin and wrap across 180 degrees (%.2f %.2f %.2f)", yaw, elevation, dist);
    CHECK(hud_reticle_shape(33, 1, 0, 1, dist, yaw - sight.twist.cur, elevation) == HUD_RET_LASER_ON,
          "a live aligned structure changes the ready laser reticle");
    CHECK(hud_reticle_shape(33, 1, 0, 1, dist, 0, 3) == HUD_RET_LASER,
          "the direct reticle's three-degree boundary is strict");
    CHECK(hud_reticle_shape(24, 1, 0, 1, dist, 0, 0) == HUD_RET_MISSILE &&
          hud_reticle_shape(24, 1, 0, 0, 0, 0, 0) == HUD_RET_MISSILE_LOCK,
          "the unguided rocket reticle uses the retail order of shapes");
    CHECK(hud_reticle_shape(27, 1, 1, 1, dist, 5, 5) == HUD_RET_MISSILE_LOCK,
          "guided missile reticles follow the seeker");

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

    static structures stations;
    stations.n = 2;
    squad.scene_structures = &stations;
    squad.u[1].placed = 1;
    squad.u[0].side = 1;
    CHECK(units_squad_order(&squad, NULL, 1, UNIT_ORDER_ATTACK, STRUCT_ID + 1, -1) == 2 &&
          squad.u[1].order_target == 0x401, "attack sends the selected structure to the AI");
    CHECK(units_squad_order(&squad, NULL, 1, UNIT_ORDER_DEFEND, STRUCT_ID + 1, -1) == 3 &&
          squad.u[1].order_target == 0x401, "defend patrols the selected structure");
    int accepted = squad.u[1].order_n;
    CHECK(units_squad_order(&squad, NULL, 1, UNIT_ORDER_FLANK, STRUCT_ID + 1, -1) == 8 &&
          squad.u[1].order_n == accepted, "flank refuses a structure");
    stations.s[1].dead = 1;
    CHECK(units_squad_order(&squad, NULL, 1, UNIT_ORDER_ATTACK, STRUCT_ID + 1, -1) == -1 &&
          squad.u[1].order_n == accepted, "an already destroyed structure cannot receive an attack order");
    squad.u[0].side = 0;
    CHECK(units_squad_order(&squad, NULL, 1, UNIT_ORDER_ATTACK, 0, -1) == 8 &&
          squad.u[1].order_n == accepted, "attack refuses a friendly vehicle");

    squad.cov_loaded = 1;
    squad.ncov = 1;
    squad.cov_taken[0] = 1;
    CHECK(units_squad_order(&squad, NULL, 1, UNIT_ORDER_COVER, -1, -1) == 9 &&
          squad.u[1].order_n == accepted, "occupied cover does not confirm a cover order");
    squad.cov_taken[0] = 0;
    squad.u[0].side = 1;
    CHECK(units_squad_order(&squad, NULL, 1, UNIT_ORDER_COVER, 3, -1) == 4 &&
          squad.u[1].order_target == 0x200, "cover uses the nearest hostile when the selected gear is friendly");

    static units traffic;
    traffic.n = 2;
    traffic.u[0].gm.stand = traffic.u[1].gm.stand = 200;
    traffic.u[1].placed = 1;
    traffic.u[1].s.z = 500;
    sim_gear mover = {.vclass = 1, .on_ground = 1};
    units_motion motion = {.vehicles = &traffic, .mover = 0};
    float move[3] = {0, 0, 1000}, velocity[3] = {0, 0, 10};
    units_resolve_motion(&motion, &mover, move, velocity);
    CHECK(motion.other == 1 && fabsf(move[2] - 100) < 0.01f && fabsf(velocity[2]) < 0.001f,
          "a fast gear stops at the sum of the contact radii");
    mover.z = 120;
    move[2] = -30; velocity[2] = -3;
    units_resolve_motion(&motion, &mover, move, velocity);
    CHECK(motion.other == -1 && move[2] == -30, "a gear can back out of an initial overlap");
    traffic.u[1].s.y = 600;
    move[2] = 500; velocity[2] = 5;
    units_resolve_motion(&motion, &mover, move, velocity);
    CHECK(motion.other == -1 && move[2] == 500, "an aircraft above the contact radius leaves the ground path clear");
    traffic.impact_damage = 1;
    traffic.u[0].s.vclass = traffic.u[0].cb.vclass = 1;
    traffic.u[0].cb.armor[1] = 100;
    traffic.u[0].cb.internal[1] = 100;
    traffic.u[1].s.y = 0;
    mover.z = 0;
    move[2] = 500; velocity[2] = 30;
    units_resolve_motion(&motion, &mover, move, velocity);
    CHECK(traffic.u[0].cb.armor[1] == 80 && (traffic.u[0].cb.fall & ANIM_FALLB),
          "a hard frontal impact damages the torso and starts the fall animation");
    move[2] = 500; velocity[2] = 30;
    units_resolve_motion(&motion, &mover, move, velocity);
    CHECK(traffic.u[0].cb.armor[1] == 80, "continuous contact does not deal a second impact's damage");

    static structures minefield;
    minefield.n = minefield.nmines = 1;
    minefield.mine[0].centre[1] = -100;
    minefield.mine[0].centre[2] = 600;
    minefield.mine[0].radius = 160;
    traffic.n = 1;
    traffic.scene_structures = &minefield;
    traffic.mine_trigger = detonate_test_mine;
    traffic.mine_ctx = &minefield;
    traffic.u[0].cb.armor[4] = traffic.u[0].cb.armor[5] = 40;
    traffic.u[0].cb.internal[4] = traffic.u[0].cb.internal[5] = 100;
    traffic.impact_damage = 0;
    move[2] = 1000; velocity[2] = 4;
    units_resolve_motion(&motion, &mover, move, velocity);
    CHECK(move[2] == 0 && velocity[1] > 0 && velocity[2] < 0 && !minefield.s[0].dead &&
          traffic.u[0].cb.armor[4] == 40, "mine rebounds without detonating when collision damage is off");
    traffic.impact_damage = 1;
    move[2] = 1000; velocity[1] = 0; velocity[2] = 4;
    units_resolve_motion(&motion, &mover, move, velocity);
    CHECK(minefield.s[0].dead && traffic.u[0].cb.armor[4] == 38 && traffic.u[0].cb.armor[5] == 38,
          "an armed mine chips both legs before detonating");
    move[2] = 1000; velocity[2] = 4;
    units_resolve_motion(&motion, &mover, move, velocity);
    CHECK(move[2] == 1000 && traffic.u[0].cb.armor[5] == 38, "spent mines can be crossed");

    anim_event throw_markers[] = {{.frame = 26, .foot = -1, .stance = 1}, {.frame = 27, .foot = 0, .stance = -1}};
    anim3di throw_clip = {.frames = 46, .fps = 30, .nev = 2, .ev = throw_markers};
    anim_player throwing = {.cur = 8, .next = 8, .frame = 24, .an = &throw_clip};
    unsigned throw_flags = ANIM_GRENADE;
    anim_advance(&throwing, NULL, 7, &throw_flags, 0);
    CHECK(throwing.frame == 25 && !(throw_flags & ANIM_STANCE), "grenade stays held before the release marker");
    anim_advance(&throwing, NULL, 27, &throw_flags, 0);
    CHECK(throwing.frame == 29 && (throw_flags & ANIM_STANCE), "a long step still crosses the grenade release marker");

    anim3di walk_clip = {.frames = 200, .fps = 30};
    anim_player frequent = {.cur = 10, .next = 10, .an = &walk_clip, .rate = 3};
    anim_player batched = frequent;
    unsigned walk_flags = 0;
    for (int i = 0; i < 200; i++) anim_advance(&frequent, NULL, 1, &walk_flags, 0);
    for (int i = 0; i < 8; i++) anim_advance(&batched, NULL, 25, &walk_flags, 0);
    CHECK(frequent.frame == 45 && batched.frame == frequent.frame && batched.phase == frequent.phase,
          "30 fps Gear clip at 1.5x advances 45 frames per second at either update rate");
    frequent = (anim_player){.cur = 10, .next = 10, .an = &walk_clip, .blending = 1};
    batched = frequent;
    for (int i = 0; i < 200; i++) anim_advance(&frequent, NULL, 1, &walk_flags, 0);
    anim_advance(&batched, NULL, 200, &walk_flags, 0);
    CHECK(!frequent.blending && !batched.blending && frequent.frame == 20 && batched.frame == 20 &&
          batched.phase == frequent.phase, "the ten-frame blend carries remaining time into the clip");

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
    float pan = 0, tilt = 0;
    for (int f = 0; f < 4; f++) {
        pan = hg_axis_step(&ax[AX_TORSO_PAN], 18, 1, 0, 0);
        tilt = hg_axis_step(&ax[AX_TORSO_TILT], 18, 1, 0, 0);
    }
    CHECK(fabsf(pan - 5.932617f) < 1e-4f && fabsf(tilt - 7.910156f) < 1e-4f,
          "original torso keyboard acceleration: pan %g, tilt %g", pan, tilt);
    hg_axis_set(&ax[AX_TORSO_TILT], -18);
    CHECK(fabsf(hg_axis_step(&ax[AX_TORSO_TILT], 18, 0, 0, 0) + 18) < 0.002f,
          "direct input takes over the tilt axis");
    hg_axis_set(&ax[AX_TORSO_TILT], 0);
    float last_sample = 0;
    hg_axis_joystick(&ax[AX_TORSO_TILT], 24, &last_sample, 0);
    tilt = hg_axis_joystick(&ax[AX_TORSO_TILT], 0, &last_sample, 0);
    CHECK(fabsf(tilt - 24) < 0.002f, "without auto center, releasing the stick holds the torso");
    tilt = hg_axis_joystick(&ax[AX_TORSO_TILT], -8, &last_sample, 0);
    CHECK(fabsf(tilt - 16) < 0.002f, "opposite joystick movement reduces the held angle");
    hg_axis_joystick(&ax[AX_TORSO_TILT], -8, &last_sample, 1);
    tilt = hg_axis_joystick(&ax[AX_TORSO_TILT], 0, &last_sample, 1);
    CHECK(tilt == 0, "auto center returns the torso to zero when the stick is released");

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
    radar_next_mode(&r);
    radar_step(&r, 0);
    CHECK(r.mode == 2, "next radar mode starts with the large radar (%d)", r.mode);
    radar_cycle_mfd(&r, MFD_SPEED);
    CHECK(r.layout.mfd[MFD_SPEED] == 10, "speed panel cycles from throttle to mode ten");
    radar_cycle_mfd(&r, MFD_AUX29);
    CHECK(r.layout.mfd[MFD_AUX29] == 0, "MFD modes wrap after thirteen");
    r.saved = r.layout;
    r.saved.radar_mode = 2;
    r.saved.compass = 0;
    r.hud_saved = 1;
    CHECK(radar_toggle_hud(&r) && r.hud == 2 && !r.layout.compass, "F11 recalls the saved HUD");
    CHECK(radar_toggle_hud(&r) && r.hud == 0, "saved HUD wraps to off");
    CHECK(radar_toggle_hud(&r) && r.hud == 1 && r.layout.compass, "F11 restores the default HUD");
    radar_step(&r, 0);
    CHECK(r.mode == 1 && r.layout.mfd[MFD_SPEED] == MFD_THROTTLE, "default HUD restores radar and speed");

    views v;
    views_init(&v, 0);
    CHECK(!views_zoom(&v, 1.0f), "no change at 1");
    CHECK(views_zoom(&v, 2.0f) && v.zoom == 2.0f, "the cockpit takes zoom_factor");
    v.view = VIEW_TRACK;
    views_zoom(&v, 3.0f);
    CHECK(v.zoom == 1.0f, "the track view keeps its own zoom (%g)", v.zoom);

    views rise_frequent, rise_batched;
    views_init(&rise_frequent, 0);
    views_init(&rise_batched, 0);
    camera fine = {.y = 300}, coarse = fine;
    const float rise_eye[] = {100, 300, 200};
    views_rise(&rise_frequent, 0, 0, rise_eye, 90, &fine);
    views_rise(&rise_batched, 0, 0, rise_eye, 90, &coarse);
    for (int tick = 1; tick <= 200; tick++) views_rise(&rise_frequent, tick, 1, rise_eye, 100, &fine);
    views_rise(&rise_batched, 200, 200, rise_eye, 100, &coarse);
    CHECK(fabsf(fine.yaw - 91.4f) < 0.001f && fabsf(fine.yaw - coarse.yaw) < 0.001f,
          "wreck camera rotation follows elapsed time at either update rate (%g vs %g)", fine.yaw, coarse.yaw);
    CHECK(fabsf(fine.y - coarse.y) < 0.02f && fine.pitch == -90,
          "wreck camera still rises straight above the scene");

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

    raster_clear(&target, 0xffc08040u);
    const raster_depth_plane plane = {.dy = 0.5f, .origin = 0.75f};
    target.depth[1] = 2;   /* foreground geometry covering part of the shadow */
    raster_shadow_triangle(&target, &a, &b, &c, &plane, 0);
    CHECK(target.color[0] == 0xff604020u && target.depth[0] == 1, "flat shadow alpha and depth");
    CHECK(target.color[1] == 0xffc08040u && target.depth[1] == 2, "foreground geometry occludes shadows");
    raster_vertex overlap = {.x = 4, .y = 2, .iw = 2};
    raster_shadow_triangle(&target, &a, &overlap, &c, &plane, 0);
    CHECK(target.color[0] == 0xff604020u, "overlapping faces sharing a shadow plane blend once");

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

    if (argc > 1) check_stock_mission_scenes(argv[1]);
    if (fails) { printf("test_views: %d failures\n", fails); return 1; }
    printf("test_views: ok\n");
    return 0;
}
