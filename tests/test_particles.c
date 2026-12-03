/*
 * test_particles - the particle engine's lifetimes and frames (HGSIM 0x10079c54 and its kinds), with the default
 * types (no PartSpec.ini) and a view that sees everything.
 */
#include "../src/particles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static int effects;
static void eff(void *ctx, int type, const float at[3]) { (void)ctx; (void)at; if (type == 0x49) effects++; }

static void rail_endpoint(void *ctx, int type, const float at[3])
{
    if (type != 0x49) return;
    int *counts = ctx;
    int point = (int)(at[2] / 100.0f);
    if (point < 1 || point > 15 || !(point & 1) || at[2] != 100.0f * (float)point) return;
    if (at[0] == 0) counts[0]++;
    if (at[0] == 300) counts[1]++;
}

static void view(particles *p, int software)
{
    part_view v;
    memset(&v, 0, sizeof v);
    v.cam.fov = 90;
    v.w = 640; v.h = 480;
    v.far = 125000;
    v.camdist = 4906;
    v.zoom = 1;
    v.software = software;
    particles_set_view(p, &v);
}

static int alive_after(particles *p, int ticks, int step)
{
    for (int c = step; c <= ticks; c += step) particles_frame(p, c, eff, NULL);
    return particles_count(p);
}

static const raster_texture *no_texture(void *ctx, const char *name)
{
    (void)ctx;
    (void)name;
    return NULL;
}

static void spawn_spray(particles *p, int clock, const float at[3], const float velocity[3])
{
    particles_spray(p, clock, at, velocity, 0x10);
}

static void check_motion(void (*spawn)(particles *, int, const float *, const float *),
                         const char *kind, const float at[3], const float velocity[3], int ticks)
{
    particles *frequent = particles_new(NULL, NULL), *batched = particles_new(NULL, NULL);
    raster_target a = {0}, b = {0};
    if (!frequent || !batched || raster_init(&a, 320, 240) || raster_init(&b, 320, 240)) {
        CHECK(0, "allocate %s test scene", kind);
        goto done;
    }
    view(frequent, 0);
    view(batched, 0);
    const size_t bytes = (size_t)a.w * a.h * sizeof *a.color;
    camera cam = {.fov = 90};

    srand(1);
    int expected_random = rand();
    srand(1);
    spawn(frequent, 0, at, velocity);
    particles_frame(frequent, 0, NULL, NULL);
    raster_clear(&a, 0);
    particles_draw(frequent, &a, &cam, NULL, no_texture, NULL);
    raster_clear(&b, 0);
    particles_draw(frequent, &b, &cam, NULL, no_texture, NULL);
    CHECK(!memcmp(a.color, b.color, bytes), "redrawing at the same tick leaves %s unchanged", kind);
    alive_after(frequent, ticks, 1);
    raster_clear(&a, 0);
    particles_draw(frequent, &a, &cam, NULL, no_texture, NULL);
    CHECK(memcmp(a.color, b.color, bytes), "%s moves when simulation time advances", kind);

    spawn(batched, 0, at, velocity);
    particles_frame(batched, 0, NULL, NULL);
    alive_after(batched, ticks, ticks);
    raster_clear(&b, 0);
    particles_draw(batched, &b, &cam, NULL, no_texture, NULL);
    CHECK(!memcmp(a.color, b.color, bytes), "%s at tick %d matches for frequent and batched updates", kind, ticks);
    CHECK(rand() == expected_random, "%s leaves the game's random sequence unchanged", kind);
done:
    raster_free(&a);
    raster_free(&b);
    particles_free(frequent);
    particles_free(batched);
}

int main(void)
{
    particles *p = particles_new(NULL, NULL);
    float at[3] = {0, 0, 1000}, d[3] = {0, 0, 100};
    view(p, 0);
    /* the tracer glow lasts 0x17 ticks (0x10083dde), the missile trail 0x6f (0x10081afb), the smoke 0x16b (0x1007ffb3) */
    particles_tracer(p, 0, at, d);
    CHECK(particles_count(p) == 1, "tracer spawned %d", particles_count(p));
    CHECK(alive_after(p, 0x16, 1) == 1 && alive_after(p, 0x17, 0x17) == 0, "tracer life");
    particles_missile(p, 0, at, d);
    CHECK(alive_after(p, 0x6e, 0x6e) == 1, "missile alive at 0x6e");
    particles_frame(p, 0x6f, eff, NULL);
    CHECK(particles_count(p) == 0, "missile gone at 0x6f");
    particles_smoke(p, 0, at, d);
    particles_frame(p, 0x16a, eff, NULL);
    CHECK(particles_count(p) == 1, "smoke alive at 0x16a");
    particles_frame(p, 0x16b, eff, NULL);
    CHECK(particles_count(p) == 0, "smoke gone at 0x16b");
    particles_footstep(p, 0, 1, at, d);
    particles_frame(p, 181, eff, NULL);
    CHECK(particles_count(p) == 1, "footstep dust alive for one sim second");
    particles_frame(p, 182, eff, NULL);
    CHECK(particles_count(p) == 0, "footstep dust gone after one sim second");
    particles_damage_smoke(p, 0, 1, at, d);
    particles_frame(p, 543, eff, NULL);
    CHECK(particles_count(p) == 1, "damage smoke alive for three sim seconds");
    particles_frame(p, 544, eff, NULL);
    CHECK(particles_count(p) == 0, "damage smoke expired");
    /* behind the eye: no system */
    float back[3] = {0, 0, -1000};
    particles_tracer(p, 0, back, d);
    CHECK(particles_count(p) == 0, "behind the eye %d", particles_count(p));
    /* the spray is the 3D renderers' only (0x1008514d) */
    view(p, 1);
    particles_spray(p, 0, at, d, 0x10);
    CHECK(particles_count(p) == 0, "spray in software %d", particles_count(p));
    view(p, 0);
    particles_spray(p, 0, at, d, 0x10);
    CHECK(particles_count(p) == 1, "spray in 3D %d", particles_count(p));
    particles_frame(p, 0x5b, eff, NULL);
    CHECK(particles_count(p) == 0, "spray gone at 0x5b");
    /* beams (0x100baf31): a rail gun's 8 points end k x 0x16 ticks on, each with effect 0x49; a laser's 15 segments
     * last its life; an accelerator's 15 segments k x 0x16 */
    float pts[16][3];
    for (int k = 0; k < 16; k++) { pts[k][0] = 0; pts[k][1] = 0; pts[k][2] = 100.0f * (float)k; }
    particles_beam(p, 0, 0, 4, 0, (const float (*)[3])pts);
    CHECK(particles_count(p) == 8, "rail gun points %d", particles_count(p));
    effects = 0;
    alive_after(p, 400, 1);
    CHECK(effects == 8 && particles_count(p) == 0, "rail gun effects %d left %d", effects, particles_count(p));
    int rail_ends[2] = {0};
    particles_beam(p, 0, 0, 4, 0, (const float (*)[3])pts);
    for (int k = 0; k < 16; k++) pts[k][0] = 300;
    particles_beam(p, 10, 0, 4, 0, (const float (*)[3])pts);
    particles_frame(p, 14, rail_endpoint, rail_ends);
    particles_frame(p, 400, rail_endpoint, rail_ends);
    CHECK(rail_ends[0] == 8 && rail_ends[1] == 8,
          "recycled beam slot keeps both sets of rail effects (%d and %d)", rail_ends[0], rail_ends[1]);
    particles_beam(p, 0, 1, 2, 181, (const float (*)[3])pts);
    CHECK(particles_count(p) == 15, "laser segments %d", particles_count(p));
    particles_frame(p, 181, eff, NULL);
    CHECK(particles_count(p) == 15, "laser alive at its life");
    particles_frame(p, 182, eff, NULL);
    CHECK(particles_count(p) == 0, "laser gone after");
    particles_beam(p, 0, 2, 6, 133, (const float (*)[3])pts);
    particles_frame(p, 1, eff, NULL);
    CHECK(particles_count(p) == 14, "accelerator: segment 0 gone at once (%d)", particles_count(p));
    particles_free(p);
    check_motion(spawn_spray, "ground spray", at, d, 36);
    const float sideways[3] = {70, 0, 100};
    check_motion(particles_tracer, "tracer glow", at, sideways, 20);
    check_motion(particles_missile, "missile trail", at, d, 36);
    check_motion(particles_smoke, "projectile smoke", at, d, 36);
    if (fails) { printf("test_particles: %d failures\n", fails); return 1; }
    printf("test_particles: ok\n");
    return 0;
}
