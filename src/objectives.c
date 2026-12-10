#include "objectives.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int same_ci(const char *a, const char *b)
{
    while (*a && *b && tolower((unsigned char)*a) == tolower((unsigned char)*b)) { a++; b++; }
    return !*a && !*b;
}

/* 0x10066794: a loaded nav / vehicle / structure under tag `tag` becomes a target of every objective in state 7
 * naming that tag whose mask meets its own (at most 0x28 per objective). The state: 0 as its MTBL loads (0x10066090),
 * 7 when a scope of its tag opens (0x1006663a: the record's start with the record's name, a BTAG, the "$" after an
 * MTBL chunk) while its MTBL is loaded; a scope where no objective took 7 registers nothing (the loader's mask). So:
 * the objective's MTBL loaded before the scope opened. */
static void reg(objectives *o, const char *tag, int scope, unsigned mask, int type, int idx)
{
    if (!tag[0]) return;
    for (int g = 0; g < 16; g++) {
        const mission_mtbl *t = &o->m->mtbl[g];
        for (int k = 0; k < t->nobj; k++) {
            const mission_objective *ob = &t->obj[k];
            obj_state *s = &o->st[g][k];
            if (t->seq >= scope || !(ob->type & mask) || s->ntgt >= OBJ_MAX_TARGETS || !same_ci(tag, ob->tag)) continue;
            s->tgt[s->ntgt].type = type;
            s->tgt[s->ntgt].idx = idx;
            s->ntgt++;
        }
    }
}

void objectives_free(objectives *o)
{
    for (int g = 0; g < 16; g++) {
        free(o->st[g]);
        o->st[g] = NULL;
    }
}

int objectives_init(objectives *o, const mission *m, int player_gps, unsigned player_mask, int mates)
{
    memset(o, 0, sizeof *o);
    o->m = m;
    o->mates = mates;
    /* 0x1006998c at the start: every objective pending, its times unset; the groups running. */
    for (int g = 0; g < 16; g++) {
        const mission_mtbl *t = &m->mtbl[g];
        if (t->nobj > 0) {
            o->st[g] = calloc((size_t)t->nobj, sizeof *o->st[g]);
            if (!o->st[g]) {
                objectives_free(o);
                return -1;
            }
        }
        for (int k = 0; k < t->nobj; k++) {
            obj_state *s = &o->st[g][k];
            s->state = OBJ_PENDING;
            s->start = s->end = -1;
            s->visible = t->obj[k].visible;
        }
        o->gstate[g] = GROUP_RUNNING;
        o->current[g] = -1;
    }
    /* registration in the loader's order: 0x100c1152 registers each NAVP, GPS and GT as it reads the chunk (the
     * INCLuded records in place), the player's USERSTAR where it is INCLuded (the order only matters past 0x28
     * targets) */
    int total = m->reg_seq + 1;
    for (int q = 0; q < total; q++) {
        if (player_mask && (q == m->user_seq || (m->user_seq < 0 && q == m->reg_seq))) {
            /* the shell's USERSTAR (0x100ff1e6): the player's record, then a record per wingman, each +0x18 0x4006 */
            int sc = m->user_seq >= 0 ? m->user_seq + 1 : m->reg_seq;
            reg(o, "USERSTAR", sc, player_mask, OBJT_VEHICLE, player_gps);
            for (int k = 0; k < 2; k++) if (o->mates >> k & 1) reg(o, "USERSTAR", sc, player_mask, OBJT_VEHICLE, -2 - k);
        }
        for (int i = 0; i < m->nnav && i < 0x80; i++) if (m->nav[i].seq == q) reg(o, m->nav[i].tag, m->nav[i].scope, m->nav[i].mask, OBJT_NAV, i);
        for (int i = 0; i < m->ngps; i++) if (m->gps[i].seq == q && !m->gps[i].shell) reg(o, m->gps[i].tag, m->gps[i].scope, m->gps[i].mask, OBJT_VEHICLE, i);
        for (int i = 0; i < m->ntgt; i++) if (m->tgt[i].seq == q) reg(o, m->tgt[i].tag, m->tgt[i].scope, m->tgt[i].mask, OBJT_STRUCTURE, i);
    }
    return 0;
}

void objectives_add_network_player(objectives *o, int group, int gps, int cooperative)
{
    if (group < 0 || group >= 16 || !o->m->mtbl[group].present) return;
    o->network_groups |= 1u << group;
    if (cooperative) {
        reg(o, "USERSTAR", o->m->user_seq + 1, 0x4007, OBJT_VEHICLE, gps);
    } else {
        char tag[16];
        snprintf(tag, sizeof tag, "EN%02dSTAR", group);
        reg(o, tag, o->m->reg_seq + 1, 0x4007, OBJT_VEHICLE, gps);
    }
}

unsigned objectives_type(const objectives *o, int g, int k)
{
    return o->st[g][k].called ? 0x10000u : o->m->mtbl[g].obj[k].type;
}

static int nobj(const objectives *o, int g) { return g >= 0 && g < 16 ? o->m->mtbl[g].nobj : 0; }

static int done(int s) { return s == OBJ_DONE || s == OBJ_FAILED; }

/* 0x100683d6 */
static int active(const objectives *o, int g, int k)
{
    const obj_state *s = &o->st[g][k];
    const mission_objective *ob = &o->m->mtbl[g].obj[k];
    if (done(s->state)) return 0;
    unsigned ty = objectives_type(o, g, k);
    if (ty == 0x10 || (ty >= 0x8000 && ty <= 0x8002)) return 1;
    for (int c = 0; c < ob->ncond; c++) {
        int tg = ob->cond[c].group, tk = ob->cond[c].obj;
        int ts = tk >= 0 && tk < nobj(o, tg) ? o->st[tg][tk].state : OBJ_PENDING;
        int ok = (ob->cond[c].kind == 1 && done(ts)) || (ob->cond[c].kind == 2 && ts == OBJ_DONE) ||
                 (ob->cond[c].kind == 3 && ts == OBJ_FAILED);   /* 0x1006832c */
        if (!ob->all && ok) return 1;
        if (ob->all && !ok) return 0;
    }
    return ob->all;
}

static int target_dead(const obj_world *w, int type, int idx)
{
    if (type == OBJT_VEHICLE) return w->vehicle_dead(w->ctx, idx);
    if (type == OBJT_STRUCTURE) return w->structure_dead(w->ctx, idx);
    return 0;   /* navs can't die (0x10066d3b) */
}

/* 0x10066f05 for a nav target: 1 inside, 0 outside, -1 when there is no nav or leader to measure. */
static int nav_position(objectives *o, const obj_world *w, int nav, int g, int player_group)
{
    float x, y, z;
    int flat;
    if (nav < 0 || nav >= o->m->nnav || !w->leader(w->ctx, g, &x, &y, &z, &flat)) return -1;
    const mission_nav *v = &o->m->nav[nav];
    float r = v->radius > 0 ? v->radius : 20000.0f;   /* 0x10101444 / 20000 */
    float dx = x - v->x, dy = flat ? 0.0f : y - v->y, dz = z - v->z;
    if (r * r < dx * dx + dy * dy + dz * dz) return 0;
    /* the visit counts for the player once its gear runs (flag 0x2000, set by 0x100620b8 at state 2) */
    if ((g == player_group || o->network_groups) && o->player_running && v->visit && nav < 0x80) {
        if (g == player_group && !((o->nav_seen[nav] >> g) & 1) && w->nav_reached) w->nav_reached(w->ctx, nav);
        o->nav_seen[nav] |= 1u << g;
    }
    return 1;
}

int objectives_visit_nav(objectives *o, const obj_world *w, int group, int nav)
{
    if (!o->player_running || nav < 0 || nav >= o->m->nnav || o->m->nav[nav].radius <= 0) return 0;
    return nav_position(o, w, nav, group, group) == 1;
}

/* 0x10066f05's other forms: the group's leader at a vehicle target (0x200: not destroyed, +0x18 & 6, and within 4000
 * (0x10101440) - flat when one of the two is an aircraft and the other not) or at a structure's object (0x400:
 * within 20000 (0x10101448), flat when the leader is an aircraft) */
static int at_target(const obj_world *w, int type, int idx, int g)
{
    float x, y, z, tx, ty, tz;
    int flat;
    if (!w->leader(w->ctx, g, &x, &y, &z, &flat)) return 0;
    if (type == OBJT_VEHICLE) {
        int tflat, dead;
        if (!w->vehicle_at || !w->vehicle_at(w->ctx, idx, &tx, &ty, &tz, &tflat, &dead) || dead) return 0;
        float dx = x - tx, dy = flat == tflat ? y - ty : 0.0f, dz = z - tz;
        return !(4000.0f * 4000.0f < dx * dx + dy * dy + dz * dz);
    }
    if (type == OBJT_STRUCTURE) {
        if (!w->structure_at || !w->structure_at(w->ctx, idx, &tx, &ty, &tz)) return 0;
        float dx = x - tx, dy = flat ? 0.0f : y - ty, dz = z - tz;
        return dx * dx + dy * dy + dz * dz <= 20000.0f * 20000.0f;
    }
    return 0;
}

static void set_state(objectives *o, const obj_world *w, int g, int k, int st)
{
    obj_state *s = &o->st[g][k];
    s->state = st;
    if (st != OBJ_PENDING) s->end = o->now;
    if ((st == OBJ_DONE || st == OBJ_FAILED || st == OBJ_FAILED_AI) && w->announce) w->announce(w->ctx, g, k, st);
}

static void group_end(objectives *o, int g, int st)
{
    if (g < 0 || g >= 16) return;
    o->gstate[g] = st;
    o->gend[g] = o->now;
}

/* 0x100684db */
static void step(objectives *o, const obj_world *w, int g, int k, int player_group)
{
    obj_state *s = &o->st[g][k];
    const mission_objective *ob = &o->m->mtbl[g].obj[k];
    if (done(s->state) || !active(o, g, k)) return;
    if (s->start < 0) s->start = o->now;
    int ok = 1, all_hit = 1;
    unsigned t = objectives_type(o, g, k);
    if (t == 8 || t == 0x20) {
        int any = 0;
        for (int i = 0; i < s->ntgt && !any; i++) {
            int kind = s->tgt[i].type, index = s->tgt[i].idx;
            if (kind == OBJT_NAV && index >= 0 && index < 0x80) any = (o->nav_seen[index] >> g) & 1;
            else if (kind != OBJT_NAV && w->contact_seen) any = w->contact_seen(w->ctx, kind, index, g);
        }
        ok = any;
        if (t == 0x20)
            for (int i = 0; i < nobj(o, g); i++)
                if (i != k && o->m->mtbl[g].obj[i].must && o->st[g][i].state != OBJ_DONE) ok = 0;
    } else if (t == 1 || t == 2) {
        for (int i = 0; i < s->ntgt; i++) ok = ok && target_dead(w, s->tgt[i].type, s->tgt[i].idx);
    } else if (t == 4) {
        for (int i = 0; i < s->ntgt; i++) {
            int dead = target_dead(w, s->tgt[i].type, s->tgt[i].idx);
            all_hit = all_hit && dead;
            ok = ok && !dead;
        }
        all_hit = 0;                 /* bVar5 only matters on the network */
    } else if (t == 0x100) {
        if (!o->network_groups && g != player_group && o->current[g] != k) ok = 0;
        for (int i = 0; i < s->ntgt; i++)
            if (s->tgt[i].type == OBJT_NAV) ok = ok && nav_position(o, w, s->tgt[i].idx, g, player_group) == 1;
            else ok = ok && at_target(w, s->tgt[i].type, s->tgt[i].idx, g);
    } else if (t == 0x2000) {
        for (int i = 0; i < s->ntgt; i++)
            if (s->tgt[i].type == OBJT_NAV) ok = ok && nav_position(o, w, s->tgt[i].idx, g, player_group) == 0;
    } else if (t == 0x4000) {
        ok = 0;
        for (int i = 0; i < s->ntgt; i++)
            if (w->hit_by && w->hit_by(w->ctx, s->tgt[i].type, s->tgt[i].idx, g)) ok = 1;
    } else if (t >= 0x8000 && t <= 0x8002) {
        ok = 0;
    }
    int timed_out = ob->limit >= 0 && s->start >= 0 && ob->limit < o->now - s->start;
    int st = OBJ_PENDING;
    int ag = ob->arg_group, ak = ob->arg_obj;
    switch (t) {
    case 4:
        if (timed_out) st = ok ? OBJ_DONE : OBJ_FAILED;
        else {
            if (!ok) st = g == player_group ? OBJ_FAILED : OBJ_FAILED_AI;
            if (all_hit) st = OBJ_FAILED;
        }
        break;
    case 0: case 0x200: case 0x400: case 0x800:
        if (timed_out) st = OBJ_DONE;
        break;
    case 0x10000:
        if (ag >= 0 && ag < 16) group_end(o, ag, GROUP_WON);
        st = OBJ_DONE;
        break;
    case 0x20000:
        if (ag >= 0 && ag < 16) group_end(o, ag, GROUP_LOST);
        st = OBJ_DONE;
        break;
    case 0x40000:
        if (ag >= 0 && ag < 16 && ak >= 0 && ak < nobj(o, ag)) { o->st[ag][ak].visible = !o->st[ag][ak].visible; st = OBJ_DONE; }
        break;
    case 0x80000: case 0x100000:
        if (ag >= 0 && ag < 16 && ak >= 0 && ak < nobj(o, ag) && !done(o->st[ag][ak].state)) {
            set_state(o, w, ag, ak, t == 0x80000 ? OBJ_FAILED : OBJ_DONE);
            st = OBJ_DONE;
        }
        break;
    case 0x200000:
        if (ag >= 0 && ag < 16) {
            for (int i = 0; i < nobj(o, ag); i++) {
                o->st[ag][i].state = OBJ_PENDING;
                o->st[ag][i].start = o->st[ag][i].end = -1;
            }
            o->gstate[ag] = GROUP_RUNNING;
            st = OBJ_DONE;
        }
        break;
    case 0x400000:
        if (ag >= 0 && ag < 16 && ak >= 0 && ak < nobj(o, ag)) {
            o->st[ag][ak].state = OBJ_PENDING;
            o->st[ag][ak].start = o->st[ag][ak].end = -1;
            st = OBJ_DONE;
        }
        break;
    default:
        if (ok) st = OBJ_DONE;
        else if (timed_out) st = OBJ_FAILED;
    }
    if (st != OBJ_PENDING) set_state(o, w, g, k, st);
    else s->state = OBJ_PENDING;
}

int objectives_tick(objectives *o, int sim_ticks, const obj_world *w, int player_group)
{
    o->now = sim_ticks / 0xb5;
    for (int g = 0; g < 16; g++) {
        const mission_mtbl *t = &o->m->mtbl[g];
        if (!t->present || (o->network_groups && !(o->network_groups & (1u << g)))) continue;
        for (int k = 0; k < nobj(o, g); k++) step(o, w, g, k, player_group);
        if (o->gstate[g] == GROUP_RUNNING) {
            int won = 1, lost = 0;
            for (int k = 0; k < nobj(o, g); k++) {
                int s = o->st[g][k].state;
                if (!t->obj[k].must || s == OBJ_DONE) continue;
                won = 0;
                if (s == OBJ_FAILED || s == OBJ_FAILED_AI) lost = 1;
            }
            if (won) group_end(o, g, GROUP_WON);
            else if (lost) group_end(o, g, GROUP_LOST);
            else if (t->limit > 0 && t->limit <= o->now - o->gstart[g]) group_end(o, g, GROUP_TIMEOUT);
        }
        /* the group's current objective: its first active one of the order kinds (mask below 0x10000) */
        o->current[g] = -1;
        for (int k = 0; k < nobj(o, g); k++)
            if (active(o, g, k) && !(objectives_type(o, g, k) & 0xffff0000u)) { o->current[g] = k; break; }
    }
    return player_group >= 0 && player_group < 16 ? o->gstate[player_group] : GROUP_RUNNING;
}

int objectives_radio_slot(const objectives *o, int pg, int slot)
{
    int got = -1;
    for (int k = 0; k < nobj(o, pg); k++)
        if (o->st[pg][k].visible && objectives_type(o, pg, k) == 0x8000u + (unsigned)slot) got = k;
    return got;
}

void objectives_call(objectives *o, int pg, int k)
{
    if (k > 0 && k < nobj(o, pg)) o->st[pg][k].called = 1;
}
