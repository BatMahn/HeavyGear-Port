#include "structures.h"
#include "sim.h"

#include <math.h>
#include <string.h>

void structures_init(structures *st, const world *w)
{
    memset(st, 0, sizeof *st);
    const mission *m = world_mission(w);
    for (int i = 0; i < m->ntgt && st->n < STRUCTURES_MAX; i++, st->n++) {
        const mission_target *g = &m->tgt[i];
        int hp = g->hp < 0 ? -g->hp : g->hp;
        st->s[i].hp = hp == 32000 ? 0 : hp;
        st->s[i].boom = g->hp >= 0 ? 0x32 : (hp & 1) ? 0x24 : 0x16;   /* 0x100c1152 flags 1 / 2, 0x1001cc6c */
        st->s[i].inst = world_obj_instance(w, g->obj);
        st->s[i].wreck = world_obj_instance(w, g->alt);
        st->s[i].obj = g->obj;
        st->s[i].alt = g->alt;
        if (g->obj < 0 || m->obj[g->obj].kind != 6 || (m->obj[g->obj].flags & 0x1f0) != 0xb0) continue;
        st->s[i].mine = 1;
        if (g->hp >= 0) st->s[i].boom = 0x24;   /* a hit on a mine, 0x1001cd97 */
        float centre[3];
        float radius = world_object_sphere(w, st->s[i].inst, centre);
        if (radius <= 0 || !isfinite(radius)) continue;
        int j = st->nmines++;
        st->mine[j].target = i;
        memcpy(st->mine[j].centre, centre, sizeof centre);
        st->mine[j].radius = radius;
    }
}

int structures_hit(const structures *st, const world *w, const float p0[3], const float p1[3], float *t)
{
    int best = -1;
    float nearest = 2.0f;
    for (int i = 0; i < st->n; i++) {
        if (st->s[i].dead) continue;
        if (world_object_segment(w, st->s[i].inst, p0, p1, &nearest)) best = i;
    }
    if (best >= 0) *t = nearest;
    return best;
}

static int throw_wreckage(void *ctx, int object, const float position[3], const float matrix[9])
{
    return effects_detach(ctx, object, position, matrix, 0);
}

int structures_damage(structures *st, world *w, int i, int power, int attacker_group)
{
    if (i < 0 || i >= st->n || st->s[i].dead || st->s[i].hp == 0) return 0;
    st->s[i].hit_group = attacker_group + 1;   /* 0x1001cd10, plus one so zero means no unconsumed hit. */
    if (st->s[i].mine) st->s[i].hp = 0;
    else st->s[i].hp -= power;
    if (st->s[i].hp >= 1) return 0;
    st->s[i].hp = 0;
    st->s[i].dead = 1;
    world_destroy_obj(w, st->s[i].obj, st->s[i].alt, st->fx ? throw_wreckage : NULL, st->fx);
    return 1;
}

int structures_mine_contact(const structures *st, const float from[3], const float direction[3], float radius,
                            float *distance, float normal[3])
{
    int hit = -1;
    for (int i = 0; i < st->nmines; i++) {
        int target = st->mine[i].target;
        if (st->s[target].dead) continue;
        if (sim_sweep_sphere(from, direction, st->mine[i].centre, radius + st->mine[i].radius, distance, normal))
            hit = target;
    }
    return hit;
}
