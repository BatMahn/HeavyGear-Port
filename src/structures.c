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
        int id = st->s[i].inst;
        float x, y, z, sn, cs, centre[3];
        if (world_object_pose(w, id, &x, &y, &z, &sn, &cs)) continue;
        float radius = world_object_radius(w, id, centre);
        if (radius <= 0 || !isfinite(radius)) continue;
        int j = st->nmines++;
        st->mine[j].target = i;
        st->mine[j].centre[0] = x + centre[0] * cs + centre[2] * sn;
        st->mine[j].centre[1] = y + centre[1];
        st->mine[j].centre[2] = z + centre[2] * cs - centre[0] * sn;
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

int structures_damage(structures *st, world *w, int i, int power, int attacker_group)
{
    if (i < 0 || i >= st->n || st->s[i].dead || st->s[i].hp == 0) return 0;
    st->s[i].hit_group = attacker_group + 1;   /* 0x1001cd10, plus one so zero means no unconsumed hit. */
    if (st->s[i].mine) st->s[i].hp = 0;
    else st->s[i].hp -= power;
    if (st->s[i].hp >= 1) return 0;
    st->s[i].hp = 0;
    st->s[i].dead = 1;
    world_show_obj(w, st->s[i].obj, 0);
    if (st->s[i].alt >= 0) world_show_obj(w, st->s[i].alt, 1);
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
