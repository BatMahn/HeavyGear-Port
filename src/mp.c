#include "mp.h"
#include "fsutil.h"
#include "gear_tables.h"
#include "hgrand.h"
#include "squad.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define strcasecmp _stricmp
#else
#include <strings.h>
#endif

#define DA_MS 0x24        /* 0x10110138 */
#define DROP_MS 0x38e     /* 0x10031a86 */
#define GO_TIMEOUT_MS 30000
#define RESULT_WAIT_MS 5000
#define DA_BASE 0x42
#define WE_BASE 5
#define WE_SLOTS 8
#define AIM_BYTES 12
#define REGEN_BYTES 22
#define DA_LIFE (DA_BASE + AIM_BYTES)
#define DA_REGEN_BYTES (DA_LIFE + 4 + GEAR_ZONES)
#define WE_LIFE (WE_BASE + AIM_BYTES + 2 * WE_SLOTS)
#define WE_REGEN_BYTES (WE_LIFE + 4)
#define TEAM_REPLACEMENTS 4
#define CHAT_BYTES 79
#define GOALS_HEADER 9

enum { KILL_UNATTRIBUTED, KILL_ATTRIBUTED, KILL_TEXT_COUNT };
static const char *const default_kill_text[KILL_TEXT_COUNT] = {"destroyed.", "destroyed by"};

/* DA's status word reserves the low nibble for vehicle state and bit 13 for skating.
 * Older port builds mask off the other bits when reading those fields. */
enum {
    DA_CROUCH = 0x0010, DA_AIRBORNE = 0x0020, DA_STRAFE_L = 0x0040, DA_STRAFE_R = 0x0080,
    DA_FALLF = 0x0100, DA_FALLB = 0x0200, DA_DOWN = 0x0400, DA_RISE = 0x0800,
    DA_SKATE = 0x2000, DA_POSE = 0x4000, DA_FALL_MASK = DA_FALLF | DA_FALLB | DA_DOWN | DA_RISE
};

typedef struct {
    int  unit;            /* local unit, -1 none */
    int  slot;            /* the player's slot, -1 a mission vehicle */
    int  remote;          /* simulated elsewhere */
    int  last_clock;      /* the newest DA clock taken (0x107caba0) */
    unsigned last_ms;     /* when its last DA came (0x107cab60) */
    int  dropped, dead_seen, scores_pending;
    unsigned life;
    int  wants_replacement, formation_slot;
    unsigned pose_fall;    /* last transmitted fall phase */
    unsigned char dm[GEAR_ZONES];   /* the last DM sent / taken (0x107caa85) */
    unsigned we;          /* weapons that started firing, not yet sent (+0xbf5) */
    unsigned short we_lock[WE_SLOTS];   /* the target each pending burst started with */
    int  attacker;        /* the last one to strike it (+0x14c), wire index, -1 none */
    float aim[3];         /* aim endpoint used by the team's weapon mounts */
    int  aim_valid;
} mpv;

typedef struct {
    sim_gear motion;
    combatant combat;
} mp_initial_gear;

struct mp {
    net *n;
    units *us;
    world *w;
    hg_archive *a;
    int base, nv;
    mpv v[UNITS_MAX];                  /* by wire index */
    int local;                         /* the local player's wire index */
    int me_slot, nplayers;
    int round_number;
    int groups;                       /* authored multiplayer objective groups, 0 for legacy rounds */
    int cooperative, regeneration, local_regenerated;
    int replacements[16];             /* shared by each authored team */
    mp_initial_gear initial[NET_MAX_PLAYERS];
    objectives *goals;
    const obj_world *goal_ops;
    structures *st;
    int goals_finished;
    unsigned goal_seq[16];
    unsigned char sent_goals[16][NET_MAX_MSG];
    unsigned char sent_wrecks[STRUCTURES_MAX];
    unsigned char mine_contact[STRUCTURES_MAX];    /* wire vehicle + 1, or 0xff if the mover has no wire index */
    net_player pl[NET_MAX_PLAYERS];
    unsigned char stock_gears[NET_MAX_PLAYERS];
    int go_in[NET_MAX_PLAYERS];        /* 0x107cb430: the master's record of who is in */
    int started, ended;
    unsigned next_da, last_go, opened_at;
    unsigned result_wait;
    float lag;                         /* 0x107cb42c */
    int now_clock;                     /* this machine's sim clock as the frame began */
    int nwe;
    unsigned short deaths[UNITS_MAX][UNITS_MAX];   /* 0x1028cc2c: [killer][victim], by wire index */
    char kill_text[KILL_TEXT_COUNT][48];
    char msg[96];
    int have_msg;
};

/* Delayed traffic from the previous mission must never affect a later one. */
static int mp_send(mp *m, int to, int reliable, const unsigned char *buf, int len)
{
    if (!m->round_number) return net_send(m->n, to, reliable, buf, len);
    unsigned char scoped[NET_MAX_MSG] = {'@', (unsigned char)m->round_number};
    if (len > NET_MAX_MSG - 2) return -1;
    memcpy(scoped + 2, buf, (size_t)len);
    return net_send(m->n, to, reliable, scoped, len + 2);
}

static void p16(unsigned char *p, int v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void p32(unsigned char *p, int v) { p16(p, v & 0xffff); p16(p + 2, (int)((unsigned)v >> 16)); }
static int g16(const unsigned char *p) { return p[0] | p[1] << 8; }
static int g32(const unsigned char *p) { return (int)((unsigned)g16(p) | (unsigned)g16(p + 2) << 16); }
static int wire_int(double value)
{
    if (!isfinite(value)) return 0;
    if (value >= INT_MAX) return INT_MAX;
    if (value <= INT_MIN) return INT_MIN;
    return (int)value;
}

static int fx(float f) { return wire_int(floor((double)f * 65536.0 + 0.5)); }
static float unfx(int v) { return (float)v * (1.0f / 65536.0f); }

static void put_aim(unsigned char *b, const float aim[3])
{
    for (int i = 0; i < 3; i++) p32(b + i * 4, wire_int(roundf(aim[i])));
}

static void take_aim(mpv *v, const unsigned char *b)
{
    for (int i = 0; i < 3; i++) v->aim[i] = (float)g32(b + i * 4);
    v->aim_valid = 1;
}

static int wire_of_unit(const mp *m, int unit)
{
    for (int i = 0; i < m->nv; i++) if (m->v[i].unit == unit && unit >= 0) return i;
    return -1;
}

static int encode_lock(const mp *m, int id)
{
    if (id >= STRUCT_ID && id < STRUCT_ID + STRUCTURES_MAX) return 0x400 + id - STRUCT_ID;
    int vehicle = wire_of_unit(m, id);
    return vehicle >= 0 ? 0x200 + vehicle : 0;
}

static int decode_lock(const mp *m, int id)
{
    if (id >= 0x200 && id < 0x200 + m->nv) return m->v[id - 0x200].unit;
    if (id >= 0x400 && id < 0x400 + STRUCTURES_MAX && id - 0x400 < world_mission(m->w)->ntgt)
        return STRUCT_ID + id - 0x400;
    return -1;
}

static int slot_of_id(const mp *m, int id)
{
    for (int i = 0; i < m->nplayers; i++) if (m->pl[i].id == id) return i;
    return -1;
}

static int owns_vehicle(const mp *m, int wi, int sender)
{
    if (wi >= m->nv || m->v[wi].unit < 0 || !m->v[wi].remote) return 0;
    int slot = m->v[wi].slot;
    return sender == (slot < 0 ? 1 : m->pl[slot].id);
}

static void say(mp *m, const char *s)
{
    snprintf(m->msg, sizeof m->msg, "%s", s);
    m->have_msg = 1;
    fprintf(stderr, "mp: %s\n", s);
}

/* 0x100515b6 reads the sim file named in LANG.INI. The English and translated blocks are paired at 0x1009f6f0. */
static void load_kill_text(mp *m)
{
    const char *dir = hga_dir(m->a);
    char path[1024], file[256] = "simtext.txt", line[256];
    FILE *f = fs_find_ci(dir, "LANG.INI", path, sizeof path) ? NULL : fopen(path, "r");
    if (f) {
        while (fgets(line, sizeof line, f)) {
            if (strncmp(line, "sim file =", 10)) continue;
            const char *name = line + 10;
            name += strspn(name, " \t");
            size_t n = strcspn(name, "\r\n");
            while (n && (name[n - 1] == ' ' || name[n - 1] == '\t')) n--;
            if (n) snprintf(file, sizeof file, "%.*s", (int)n, name);
        }
        fclose(f);
    }
    if (fs_find_ci(dir, file, path, sizeof path) || !(f = fopen(path, "r"))) return;
    int mode = 0, key = -1;
    while (fgets(line, sizeof line, f)) {
        size_t n = strlen(line);
        while (n && strchr(" \t\r\n", line[n - 1])) line[--n] = 0;
        if (!n) { mode = 0; continue; }
        if (!strcmp(line, ":ENGLISH:")) { mode = 1; key = -1; continue; }
        if (!strcmp(line, ":TRANSLATED:")) { mode = 2; continue; }
        if (!strcmp(line, ":OPTIONS:")) { mode = 0; key = -1; continue; }
        if (mode == 1) {
            for (int k = 0; k < KILL_TEXT_COUNT; k++)
                if (!strcmp(line, default_kill_text[k])) key = k;
        } else if (mode == 2 && key >= 0) {
            snprintf(m->kill_text[key], sizeof m->kill_text[key], "%.*s", (int)sizeof m->kill_text[key] - 1, line);
            mode = 0;
        }
    }
    fclose(f);
}

static void say_death(mp *m, int victim, int attacker)
{
    const mpv *v = &m->v[victim];
    const char *name = v->slot >= 0 ? m->pl[v->slot].name : m->us->u[v->unit].gear;
    int ks = attacker >= 0 && attacker != victim ? m->v[attacker].slot : -1;
    int kind = ks >= 0 ? KILL_ATTRIBUTED : KILL_UNATTRIBUTED;
    const char *phrase = m->kill_text[kind][0] ? m->kill_text[kind] : default_kill_text[kind];
    char line[sizeof m->msg];
    if (ks >= 0) snprintf(line, sizeof line, "'%s' %s '%s'.", name, phrase, m->pl[ks].name);
    else snprintf(line, sizeof line, "'%s' %s", name, phrase);
    say(m, line);
}

static void chat_line(mp *m, const char *name, const char *message)
{
    char line[sizeof m->msg];
    snprintf(line, sizeof line, "%.16s: %.77s", name, message);
    for (unsigned char *p = (unsigned char *)line; *p; p++)
        if (*p < 32 || *p > 126) *p = '?';
    say(m, line);
}

int mp_chat(mp *m, int slot, const char *message)
{
    if (!m || slot < -1 || slot >= m->nplayers || slot == m->me_slot || !message) return -1;
    size_t len = strlen(message);
    if (!len) return 0;
    if (len > CHAT_BYTES) return -1;
    unsigned char b[CHAT_BYTES + 3] = {'C', 'H'};
    memcpy(b + 2, message, len + 1);
    int to = slot >= 0 ? m->pl[slot].id : 0;
    if (mp_send(m, to, 1, b, (int)len + 3)) return -1;
    if (slot < 0) chat_line(m, m->pl[m->me_slot].name, message);
    else {
        char name[17];
        snprintf(name, sizeof name, "To %.13s", m->pl[slot].name);
        chat_line(m, name, message);
    }
    return 0;
}

mp *mp_open(net *n, units *us, world *w, hg_archive *a, int base, const unsigned char *stock_gears, int stock_rules)
{
    mp *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->n = n;
    m->round_number = net_round_number(n);
    m->us = us;
    m->w = w;
    m->a = a;
    m->base = base;
    m->next_da = m->opened_at = net_ms();
    m->nplayers = net_round_players(n, m->pl);
    if (stock_gears) memcpy(m->stock_gears, stock_gears, sizeof m->stock_gears);
    m->me_slot = slot_of_id(m, net_me(n));
    if (m->me_slot < 0 || base < 0 || base > UNITS_MAX - m->nplayers) {
        free(m);
        return NULL;
    }
    load_kill_text(m);
    const mission *scene = world_mission(w);
    m->cooperative = stock_rules == NET_RULES_COOPERATIVE;
    /* Alternate Strike, Pursue, Capture and Rear Area Raid templates use an ambush formation for team two. */
    int network_template = scene->ngroups >= 2 && !strcasecmp(scene->group_form[0], "multi") &&
        (!strcasecmp(scene->group_form[1], "multi") || !strcasecmp(scene->group_form[1], "ambush"));
    if (stock_rules && (m->cooperative || network_template)) {
        m->groups = scene->ngroups;
        m->regeneration = stock_rules >= NET_RULES_REGENERATION;
        for (int g = 0; g < m->groups; g++) m->replacements[g] = TEAM_REPLACEMENTS;
        us->pgroup = mp_group(m, m->me_slot);
    }
    /* the mission's own vehicles: wire 0 .. base - 1; the master runs them */
    for (int i = 0; i < base; i++) {
        m->v[i].unit = i;
        m->v[i].slot = -1;
        m->v[i].remote = !net_is_host(n);
        m->v[i].attacker = -1;
    }
    m->nv = base;
    for (int k = 0; k < m->nplayers; k++) {
        mpv *v = &m->v[base + k];
        v->unit = -1;
        v->slot = k;
        v->formation_slot = 0;
        v->remote = k != m->me_slot;
        v->attacker = -1;
    }
    m->nv = base + m->nplayers;
    m->local = base + m->me_slot;
    if (!net_is_host(n))
        for (int i = 0; i < base; i++) us->u[i].remote = 1;
    return m;
}

void mp_close(mp *m) { free(m); }
int  mp_slot(const mp *m) { return m->me_slot; }
int  mp_count(const mp *m) { return m->nplayers; }
int  mp_template_groups(const mp *m) { return m->groups; }
int mp_group(const mp *m, int slot)
{
    if (m->cooperative) return 0;
    if (m->regeneration && m->groups == 2)
        return !!((m->stock_gears[slot] ^ m->stock_gears[0]) & NET_GEAR_SOUTH);
    return m->groups ? slot % m->groups : 15 - slot;
}

static int formation_place(const mp *m, int slot)
{
    int group = mp_group(m, slot), place = 0;
    for (int i = 0; i < slot; i++) if (mp_group(m, i) == group) place++;
    return place;
}

void mp_bind_goals(mp *m, objectives *o, const obj_world *ops, structures *st)
{
    if (!m->groups) return;
    m->goals = o;
    m->goal_ops = ops;
    m->st = st;
    for (int slot = 0; slot < m->nplayers; slot++) {
        int id = m->v[m->base + slot].unit;
        if (id < 0) continue;
        unit *u = &m->us->u[id];
        u->gps = -4 - slot;
        u->slot = formation_place(m, slot);
        m->v[m->base + slot].formation_slot = u->slot;
        int g = mp_group(m, slot);
        if (!u->slot) m->us->lead[g] = id;
        objectives_add_network_player(o, g, u->gps, m->cooperative);
    }
    if (m->cooperative) {
        for (int i = 0; i < m->base; i++) {
            const unit *u = &m->us->u[m->v[i].unit];
            if (u->placed && o->m->mtbl[u->group].present)
                o->network_groups |= 1u << u->group;
        }
    }
}

int mp_structure_authority(const mp *m)
{
    return !m || !m->groups || net_is_host(m->n);
}

void mp_mine_contact(mp *m, int target, int mover)
{
    if (!m || !m->started || !m->st || target < 0 || target >= m->st->n || !m->st->s[target].mine) return;
    int wire = wire_of_unit(m, mover);
    if (net_is_host(m->n) || wire == m->local)
        m->mine_contact[target] = (unsigned char)(wire < 0 ? 0xff : wire + 1);
}

static int free_for_all(const mp *m) { return !m->cooperative && m->groups > 2; }

static int has_replacement(const mp *m, int slot)
{
    return m->regeneration && (free_for_all(m) || m->replacements[mp_group(m, slot)] > 0);
}

int mp_unit_out(const mp *m, int unit)
{
    const int wire = wire_of_unit(m, unit);
    if (!m->us->u[unit].placed) return 1;
    return m->us->u[unit].cb.dead &&
           (wire < m->base || !has_replacement(m, m->v[wire].slot));
}

int mp_goals_tick(mp *m, int clock)
{
    objectives *o = m->goals;
    if (!o || !m->started) return GROUP_RUNNING;
    if (net_is_host(m->n) && !m->goals_finished) {
        int active[16] = {0};
        unsigned groups = o->network_groups;
        for (int g = 0; g < m->groups; g++) if (groups & (1u << g)) m->us->lead[g] = -1;
        for (int i = m->cooperative ? 0 : m->base; i < m->nv; i++) {
            int id = m->v[i].unit;
            if (id < 0) continue;
            const unit *u = &m->us->u[id];
            if (!(groups & (1u << u->group))) continue;
            if (!mp_unit_out(m, id)) active[u->group] = 1;
            if (u->placed && !u->cb.dead && m->us->lead[u->group] < 0) m->us->lead[u->group] = id;
        }
        objectives_tick(o, clock, m->goal_ops, m->us->pgroup);
        /* Co-op uses the pilots' outcome. The computer's objectives still drive its actions. */
        unsigned result_groups = m->cooperative ? groups & 1u : groups;
        int live_groups = 0, wins = 0;
        for (int g = 0; g < m->groups; g++) {
            if (!(result_groups & (1u << g)) || !active[g]) continue;
            int state = o->gstate[g];
            if (state == GROUP_RUNNING || state == GROUP_WON) {
                live_groups++;
                wins += state == GROUP_WON;
            }
        }
        /* In team missions a surviving squad still has to finish its authored goals. */
        const int each_for_itself = free_for_all(m);
        if (wins || live_groups <= each_for_itself) {
            m->goals_finished = 1;
            for (int g = 0; g < m->groups; g++) {
                if (!(result_groups & (1u << g))) continue;
                int state = o->gstate[g];
                int win = active[g] && (state == GROUP_WON || (!wins && state == GROUP_RUNNING));
                o->gstate[g] = win ? GROUP_WON : state == GROUP_TIMEOUT ? GROUP_TIMEOUT : GROUP_LOST;
                o->gend[g] = o->now;
                if (each_for_itself && o->m->mtbl[g].nobj > 1 && objectives_type(o, g, 1) == 0x200) {
                    o->st[g][1].state = win ? OBJ_DONE : OBJ_FAILED;
                    o->st[g][1].end = o->now;
                    if (m->goal_ops->announce) m->goal_ops->announce(m->goal_ops->ctx, g, 1, o->st[g][1].state);
                }
            }
        }
    }
    return m->goals_finished ? o->gstate[m->us->pgroup] : GROUP_RUNNING;
}

const char *mp_stock_gear(const mp *m, int slot)
{
    if (!m || slot < 0 || slot >= m->nplayers) return NULL;
    int encoded = m->stock_gears[slot], index = encoded & NET_GEAR_INDEX_MASK;
    if (!index && m->regeneration && (encoded & NET_GEAR_SOUTH)) return "grjagera";
    return squad_stock_gear(index - 1);
}

/* the multiplayer templates' player places: M99MSCN1 includes start00 .. start07, a nav each (the record's name
 * its tag); slot k takes start<k> (the port's pairing: the original's EN<nn>STAR records, written by the shell for
 * the session's players, aren't traced) */
static int start_nav(const mp *m, int slot, float *x, float *z, float *h)
{
    const mission *ms = world_mission(m->w);
    char want[16];
    snprintf(want, sizeof want, "start%02d", slot);
    for (int i = 0; i < ms->nnav; i++)
        if (!strcasecmp(ms->nav[i].tag, want)) {
            *x = ms->nav[i].x; *z = ms->nav[i].z;
            if (h) *h = ms->nav[i].heading;
            return 1;
        }
    return 0;
}

int mp_has_starts(const mp *m)
{
    float x, z;
    return m->groups || start_nav(m, 0, &x, &z, NULL);
}

void mp_start_pos(const mp *m, int slot, float *x, float *z, float *heading)
{
    if (m->groups) {
        const mission *scene = world_mission(m->w);
        int group = mp_group(m, slot);
        mission_start start = mission_group_start(scene, group);
        if (start.found) {
            *x = start.x; *z = start.z; *heading = start.heading;
            int place = formation_place(m, slot);
            if (!place) return;
            for (int i = 0; i < scene->nform; i++) {
                const mission_form *f = &scene->form[i];
                if (strcasecmp(f->name, scene->group_form[group]) || place >= f->nslots) continue;
                float dx = f->x[place] - f->x[0], dz = f->z[place] - f->z[0];
                float r = *heading * 3.14159265f / 180.0f, s = sinf(r), c = cosf(r);
                *x += dx * c + dz * s; *z += dz * c - dx * s;
                return;
            }
            slot = place;
        }
    }
    if (start_nav(m, slot, x, z, heading)) return;
    float r = *heading * 3.14159265f / 180.0f, off = 1500.0f * (float)slot;
    *x += off * cosf(r);
    *z -= off * sinf(r);
}

void mp_set_local(mp *m, int unit)
{
    m->v[m->local].unit = unit;
    m->us->u[unit].group = mp_group(m, m->me_slot);
}

int mp_add_remotes(mp *m, const char *gdf, const sim_gear *proto)
{
    int added = 0;
    for (int k = 0; k < m->nplayers; k++) {
        if (k == m->me_slot) continue;
        sim_gear g = *proto;
        const mission_start st = mission_group_start(world_mission(m->w), m->us->pgroup);
        g.x = st.found ? st.x : proto->x;
        g.z = st.found ? st.z : proto->z;
        float hd = st.found ? st.heading : proto->heading;
        mp_start_pos(m, k, &g.x, &g.z, &hd);
        g.heading = hd;
        const char *choice = mp_stock_gear(m, k);
        int group = mp_group(m, k), side = m->groups && group == m->us->pgroup ? 0 : 1;
        int u = units_add_player(m->us, m->w, m->a, choice ? choice : gdf, side, MP_INTERNAL_SCALE, &g);
        if (u < 0) continue;
        unit *peer = &m->us->u[u];
        if (peer->gm.stand > 0.0f) peer->s.stand = peer->gm.stand;
        if (mp_has_starts(m)) {
            int found;
            float floor = world_ground_height(m->w, g.x, g.z, &found);
            if (found) peer->s.y = floor + peer->s.stand;
        }
        peer->player = 0;
        peer->remote = 1;
        peer->group = group;
        for (int part = 0; part < peer->gm.nparts; part++) world_show_object(m->w, peer->obj[part], 1);
        m->v[m->base + k].unit = u;
        m->v[m->base + k].last_ms = net_ms();
        added++;
    }
    return added;
}

void mp_initial_gears(mp *m, const sim_gear *local)
{
    if (!m->regeneration) return;
    for (int slot = 0; slot < m->nplayers; slot++) {
        const mpv *v = &m->v[m->base + slot];
        const unit *u = &m->us->u[v->unit];
        m->initial[slot].motion = slot == m->me_slot ? *local : u->s;
        m->initial[slot].combat = u->cb;
    }
}

const char *mp_death_prompt(const mp *m)
{
    if (has_replacement(m, m->me_slot)) return "Press SPACEBAR to regenerate, or CTRL-Q to exit.";
    if (m->regeneration) return "Out of regenerations: Press SPACEBAR to advance viewpoint, or CTRL-Q to exit.";
    return "Press SPACEBAR to advance viewpoint, or CTRL-Q to exit.";
}

int mp_can_regenerate(const mp *m) { return has_replacement(m, m->me_slot); }

int mp_request_regeneration(mp *m)
{
    mpv *v = &m->v[m->local];
    if (!mp_can_regenerate(m) || !m->us->u[v->unit].cb.dead || m->goals_finished || m->ended) return 0;
    if (net_is_host(m->n)) {
        v->wants_replacement = 1;
        return 1;
    }
    unsigned char b[6] = {'R', 'Q'};
    p32(b + 2, (int)v->life);
    return mp_send(m, 1, 1, b, sizeof b) == 0;
}

int mp_take_regeneration(mp *m, sim_gear *player)
{
    if (!m->local_regenerated) return 0;
    m->local_regenerated = 0;
    *player = m->us->u[m->v[m->local].unit].s;
    return 1;
}

static void take_regeneration(mp *m, const unsigned char *b)
{
    int slot = b[2];
    if (slot >= m->nplayers) return;
    mpv *v = &m->v[m->base + slot];
    unsigned life = (unsigned)g32(b + 3);
    if (v->unit < 0 || life <= v->life) return;
    int group = mp_group(m, slot);
    /* The host sends its remaining team allowance. Reliable deliveries may be reordered across players. */
    if (b[7] < m->replacements[group]) m->replacements[group] = b[7];
    const mp_initial_gear *initial = &m->initial[slot];
    sim_gear pose = initial->motion;
    pose.x = (float)g32(b + 8);
    pose.y = (float)g32(b + 12);
    pose.z = (float)g32(b + 16);
    pose.heading = (float)(short)g16(b + 20) / 64.0f;
    units_regenerate(&m->us->u[v->unit], m->w, &pose, &initial->combat);
    v->life = life;
    v->last_clock = 0;
    v->dead_seen = v->pose_fall = v->aim_valid = v->we = 0;
    v->wants_replacement = 0;
    v->attacker = -1;
    v->last_ms = net_ms();
    v->dropped = 0;
    m->local_regenerated |= slot == m->me_slot;
    char line[64];
    snprintf(line, sizeof line, "'%s' resurrected.", m->pl[slot].name);
    say(m, line);
}

static int occupied_spawn(const mp *m, const float at[3])
{
    const float top[3] = {at[0], at[1] + 400.0f, at[2]};
    const float base[3] = {at[0], at[1] - 100.0f, at[2]};
    float t = 1.0f, normal[3];
    if (world_motion_ray(m->w, top, base, &t, normal) >= 0) return 1;
    for (int i = 0; i < m->us->n; i++) {
        const unit *u = &m->us->u[i];
        if (!u->placed) continue;
        float dx = at[0] - u->s.x, dz = at[2] - u->s.z;
        if (fabsf(at[1] - u->s.y) < 2000.0f && dx * dx + dz * dz < 2000.0f * 2000.0f) return 1;
    }
    return 0;
}

/* 0x1008a85c: pick a slot from the group's formation and skip occupied positions. */
static int replacement_position(const mp *m, const mpv *v, float at[3], float *yaw)
{
    const sim_gear *initial = &m->initial[v->slot].motion;
    const mission *scene = world_mission(m->w);
    int group = mp_group(m, v->slot);
    mission_start start = mission_group_start(scene, group);
    if (start.found) {
        for (int i = 0; i < scene->nform; i++) {
            const mission_form *f = &scene->form[i];
            if (!f->nslots || strcasecmp(f->name, scene->group_form[group])) continue;
            int first = hg_rand(f->nslots);
            if (first == v->formation_slot) first = (first + 1) % f->nslots;
            float a = start.heading * 3.14159265f / 180.0f;
            for (int k = 0; k < f->nslots; k++) {
                int spot = (first + k) % f->nslots;
                at[0] = start.x + f->x[spot] * cosf(a) + f->z[spot] * sinf(a);
                at[2] = start.z + f->z[spot] * cosf(a) - f->x[spot] * sinf(a);
                int found;
                at[1] = world_ground_height(m->w, at[0], at[2], &found) + initial->stand;
                if (!found || occupied_spawn(m, at)) continue;
                *yaw = f->heading[spot];
                return spot;
            }
            break;
        }
    }
    /* Missing or occupied formation positions can occur in custom scenarios. */
    float heading = initial->heading * 3.14159265f / 180.0f;
    for (int spot = 0; spot <= 24; spot++) {
        float a = heading + (float)((spot + 3) % 8) * 3.14159265f / 4.0f;
        float distance = (float)((spot + 7) / 8) * 2500.0f;
        at[0] = initial->x + sinf(a) * distance;
        at[2] = initial->z + cosf(a) * distance;
        int found;
        at[1] = world_ground_height(m->w, at[0], at[2], &found) + initial->stand;
        if (!found || occupied_spawn(m, at)) continue;
        *yaw = initial->heading;
        return v->formation_slot;
    }
    return -1;
}

static void grant_replacements(mp *m)
{
    if (!m->regeneration || !net_is_host(m->n) || m->goals_finished || m->ended) return;
    for (int slot = 0; slot < m->nplayers; slot++) {
        mpv *v = &m->v[m->base + slot];
        if (!v->wants_replacement || v->unit < 0) continue;
        if (!has_replacement(m, slot) || v->dropped) {
            v->wants_replacement = 0;
            continue;
        }
        if (!m->us->u[v->unit].cb.dead) continue;
        float at[3], yaw;
        int formation_slot = replacement_position(m, v, at, &yaw);
        if (formation_slot < 0) continue;
        int group = mp_group(m, slot);
        unsigned char b[REGEN_BYTES] = {'R', 'P', (unsigned char)slot};
        p32(b + 3, (int)(v->life + 1));
        b[7] = free_for_all(m) ? 0xff : (unsigned char)(m->replacements[group] - 1);
        for (int k = 0; k < 3; k++) p32(b + 8 + 4 * k, wire_int(roundf(at[k])));
        p16(b + 20, (int)(remainderf(yaw, 360.0f) * 64.0f));
        if (!mp_send(m, 0, 1, b, sizeof b)) {
            v->formation_slot = formation_slot;
            take_regeneration(m, b);
        }
    }
}

int mp_started(const mp *m) { return m->started; }
int mp_remote(const mp *m, int unit)
{
    int i = wire_of_unit(m, unit);
    return i >= 0 && m->v[i].remote;
}

int mp_remote_aim(const mp *m, int unit, float aim[3])
{
    if (!m) return 0;
    int i = wire_of_unit(m, unit);
    if (i < 0 || !m->v[i].remote || !m->v[i].aim_valid) return 0;
    memcpy(aim, m->v[i].aim, sizeof m->v[i].aim);
    return 1;
}

/* ---- sending */

static void damage_levels(const combatant *c, unsigned char levels[GEAR_ZONES])
{
    for (int z = 0; z < GEAR_ZONES; z++) {
        int lv = 0;
        if (c->ztotal[z]) lv = 15 - (int)((c->internal[z] * 0.5f + c->armor[z] * 0.5f) * 3.0f / (float)c->ztotal[z]);
        if (lv < 0) lv = 0;
        if (lv > 15) lv = 15;
        levels[z] = (unsigned char)(c->internal[z] >= 1e-7f && !c->zone_gone[z] ? lv : lv | 0x10);
    }
}

static void send_da(mp *m, int wi, int clock, const sim_control *player)
{
    mpv *v = &m->v[wi];
    if (v->unit < 0) return;
    const unit *u = &m->us->u[v->unit];
    unsigned char b[DA_REGEN_BYTES];
    memset(b, 0, sizeof b);
    b[0] = 'D'; b[1] = 'A';
    b[2] = (unsigned char)wi;
    int tw = u->target >= 0 ? wire_of_unit(m, u->target) : -1;
    p16(b + 3, tw >= 0 ? 0x200 | tw : 0x1000);
    p16(b + 5, v->attacker >= 0 ? v->attacker : 0xffff);
    int state = u->cb.dead ? 4 : 2;   /* +0x4f0: 2 running, 4 destroyed */
    const sim_gear *g = &u->s;
    unsigned flags = (unsigned)state | DA_POSE;
    if (g->skating) flags |= DA_SKATE;
    if (g->crouched) flags |= DA_CROUCH;
    if (g->ground_clearance >= 60.0f || g->jumping) flags |= DA_AIRBORNE;
    if (player ? player->straffe_l : u->ai_straffe < 0) flags |= DA_STRAFE_L;
    else if (player ? player->straffe_r : u->ai_straffe > 0) flags |= DA_STRAFE_R;
    if (g->body & ANIM_FALLF) flags |= DA_FALLF;
    if (g->body & ANIM_FALLB) flags |= DA_FALLB;
    if (g->body & ANIM_DOWN) flags |= DA_DOWN;
    if (g->body & ANIM_RISE) flags |= DA_RISE;
    p16(b + 7, (int)flags);
    p32(b + 0xa, clock);
    p32(b + 0xe, wire_int(u->s.x)); p32(b + 0x12, wire_int(u->s.y)); p32(b + 0x16, wire_int(u->s.z));
    p32(b + 0x1a, fx(u->s.pitch.cur)); p32(b + 0x1e, fx(u->s.heading)); p32(b + 0x22, fx(u->s.roll.cur));
    p32(b + 0x26, wire_int(u->s.stand)); p32(b + 0x2a, wire_int(u->s.stand));
    p32(b + 0x2e, fx(u->s.speed)); p32(b + 0x32, fx(u->s.thr.cur)); p32(b + 0x36, fx(u->s.turn_rate));
    p32(b + 0x3a, fx(u->s.twist.cur)); p32(b + 0x3e, fx(u->s.tilt.cur));
    if (v->aim_valid) put_aim(b + DA_BASE, v->aim);
    int length = v->aim_valid ? DA_BASE + AIM_BYTES : DA_BASE;
    if (m->regeneration && v->slot >= 0) {
        /* Include current damage so a peer catching up after a replacement has a complete snapshot. */
        b[9] = (unsigned char)v->aim_valid;
        p32(b + DA_LIFE, (int)v->life);
        damage_levels(&u->cb, b + DA_LIFE + 4);
        length = sizeof b;
    }
    mp_send(m, 0, 0, b, length);
}

static void send_we(mp *m, int wi)
{
    mpv *v = &m->v[wi];
    if (!v->we) return;
    unsigned char b[WE_REGEN_BYTES] = {'W', 'E', (unsigned char)wi, 0, 0};
    p16(b + 3, (int)v->we);
    int have_lock = 0;
    for (int k = 0; k < WE_SLOTS; k++) if (v->we & (1u << k)) {
        p16(b + WE_BASE + AIM_BYTES + 2 * k, v->we_lock[k]);
        if (v->we_lock[k]) have_lock = 1;
    }
    v->we = 0;
    if (v->aim_valid) put_aim(b + WE_BASE, v->aim);
    int length = !v->aim_valid ? WE_BASE : have_lock ? WE_LIFE : WE_BASE + AIM_BYTES;
    if (m->regeneration && v->slot >= 0) {
        p32(b + WE_LIFE, (int)v->life);
        length = sizeof b;
    }
    mp_send(m, 0, 0, b, length);
}

static void send_dm(mp *m, int wi)
{
    mpv *v = &m->v[wi];
    if (v->unit < 0) return;
    const combatant *c = &m->us->u[v->unit].cb;
    unsigned char b[0x16];
    b[0] = 'D'; b[1] = 'M';
    b[2] = (unsigned char)wi;
    p16(b + 3, v->attacker >= 0 ? v->attacker : 0xffff);
    damage_levels(c, b + 5);
    if (memcmp(v->dm, b + 5, GEAR_ZONES) && !mp_send(m, 0, 1, b, sizeof b))
        memcpy(v->dm, b + 5, GEAR_ZONES);
}

static int send_ki(mp *m, int victim)
{
    if (m->regeneration) {
        unsigned char b[3 + 2 * UNITS_MAX] = {'K', 'I', (unsigned char)victim};
        for (int k = 0; k < m->nv; k++) p16(b + 3 + 2 * k, m->deaths[k][victim]);
        return mp_send(m, 0, 1, b, 3 + 2 * m->nv);
    }
    unsigned char b[0xc] = {'K', 'I'};
    for (int k = 0; k < m->nplayers; k++)
        b[2 + k] = (unsigned char)m->deaths[m->base + k][victim];
    return mp_send(m, 0, 1, b, sizeof b);
}

static void send_pending_scores(mp *m)
{
    for (int i = 0; i < m->nv; i++)
        if (m->v[i].scores_pending && send_ki(m, i) == 0) m->v[i].scores_pending = 0;
}

static void send_mine_contacts(mp *m)
{
    if (!m->st || net_is_host(m->n)) return;
    for (int i = 0; i < m->st->n; i++) {
        if (!m->mine_contact[i]) continue;
        unsigned char b[4] = {'M', 'C'};
        p16(b + 2, i);
        if (mp_send(m, 1, 1, b, sizeof b)) return;
        m->mine_contact[i] = 0;
    }
}

static void send_goals(mp *m)
{
    if (!m->goals || !net_is_host(m->n)) return;
    const objectives *o = m->goals;
    for (int i = 0; i < m->st->n; i++) {
        if (!m->st->s[i].dead || m->sent_wrecks[i]) continue;
        unsigned char b[5] = {'S', 'X'};
        p16(b + 2, i);
        b[4] = m->mine_contact[i];
        if (!mp_send(m, 0, 1, b, b[4] ? 5 : 4)) m->sent_wrecks[i] = 1;
    }
    for (int g = 0; g < m->groups; g++) {
        if (!(o->network_groups & (1u << g))) continue;
        int n = o->m->mtbl[g].nobj;
        if (n > NET_MAX_MSG - GOALS_HEADER - (m->round_number ? 2 : 0)) continue;
        unsigned char b[NET_MAX_MSG] = {'M', 'O', (unsigned char)g};
        b[7] = (unsigned char)(m->goals_finished ? o->gstate[g] : GROUP_RUNNING);
        b[8] = (unsigned char)n;
        for (int k = 0; k < n; k++) b[GOALS_HEADER + k] = (unsigned char)(o->st[g][k].state | o->st[g][k].visible << 4);
        int len = GOALS_HEADER + n;
        if (!memcmp(b + 7, m->sent_goals[g] + 7, (size_t)len - 7)) continue;
        p32(b + 3, (int)++m->goal_seq[g]);
        if (!mp_send(m, 0, 1, b, len)) memcpy(m->sent_goals[g] + 7, b + 7, (size_t)len - 7);
    }
}

/* ---- receiving */

static float ground(mp *m, float x, float z)
{
    int f;
    float h = world_ground_height(m->w, x, z, &f);
    return f ? h : -1e9f;
}

static void take_damage_levels(combatant *c, const unsigned char *levels)
{
    for (int z = 0; z < GEAR_ZONES; z++) {
        if (c->zone_gone[z] || c->ztotal[z] <= 0) continue;
        int x = levels[z];
        /* 0x10033a8a shows (15 - level) x zone +0x38 / 3 as both internal and armor. */
        c->armor[z] = c->internal[z] = (float)(15 - (x & 0xf)) * (float)c->ztotal[z] / 3.0f;
        if (x & 0x10) combat_destroy_zone(c, z + 1);
    }
}

static void take_da(mp *m, const unsigned char *b, int len, int from, int *clock_out)
{
    if (len < DA_BASE) return;
    int wi = b[2];
    if (!owns_vehicle(m, wi, from)) return;
    mpv *v = &m->v[wi];
    int has_life = m->regeneration && v->slot >= 0;
    if (has_life && (len != DA_REGEN_BYTES || (unsigned)g32(b + DA_LIFE) != v->life)) return;
    int clk = g32(b + 0xa);
    if (clk < v->last_clock) return;       /* an older state */
    v->last_clock = clk;
    v->last_ms = net_ms();
    if (from == 1 && clock_out && clk > *clock_out) *clock_out = clk;   /* the master's clock (0x10032cbe) */
    unit *u = &m->us->u[v->unit];
    if (v->dropped) {   /* back again (0x10031a86: shown) */
        v->dropped = 0;
        u->placed = 1;
        for (int k = 0; k < u->gm.nparts; k++) world_show_object(m->w, u->obj[k], 1);
    }
    int tc = g16(b + 3);
    u->target = (tc & 0xf00) == 0x200 && (tc & 0xff) < m->nv ? m->v[tc & 0xff].unit : -1;
    int att = g16(b + 5);
    v->attacker = att < m->nv ? att : -1;
    int flags = g16(b + 7);
    u->s.x = (float)g32(b + 0xe); u->s.y = (float)g32(b + 0x12); u->s.z = (float)g32(b + 0x16);
    u->s.pitch.cur = unfx(g32(b + 0x1a)); u->s.heading = unfx(g32(b + 0x1e)); u->s.roll.cur = unfx(g32(b + 0x22));
    u->s.stand = (float)g32(b + 0x26);
    u->s.speed = unfx(g32(b + 0x2e)); u->s.throttle = unfx(g32(b + 0x32)); u->s.turn_rate = unfx(g32(b + 0x36));
    u->s.spd.cur = u->s.speed; u->s.thr.cur = u->s.throttle; u->s.turn.cur = u->s.turn_rate;
    u->s.reverse = u->s.speed < -0.001f;
    u->s.twist.cur = unfx(g32(b + 0x3a)); u->s.tilt.cur = unfx(g32(b + 0x3e));
    if (len >= DA_BASE + AIM_BYTES && (!has_life || b[9])) take_aim(v, b + DA_BASE);
    u->s.skating = (flags & DA_SKATE) != 0;
    if (flags & DA_POSE) {
        u->s.crouched = (flags & DA_CROUCH) != 0;
        u->s.jumping = (flags & DA_AIRBORNE) != 0;
        u->ai_straffe = flags & DA_STRAFE_L ? -1 : (flags & DA_STRAFE_R ? 1 : 0);
        unsigned fall = (unsigned)flags & DA_FALL_MASK;
        /* A short rise can finish between snapshots. Continue the clip when the sender stands. */
        if (fall != v->pose_fall) {
            if (!fall && !(v->pose_fall & DA_RISE) && (u->s.body & ANIM_BUSY)) {
                u->s.body &= ~(unsigned)ANIM_DOWN;
                u->s.body |= ANIM_RISE;
            }
            v->pose_fall = fall;
            if (fall) {
                u->s.body &= ~(unsigned)ANIM_BUSY;
                if (fall & DA_FALLF) u->s.body |= ANIM_FALLF;
                if (fall & DA_FALLB) u->s.body |= ANIM_FALLB;
                if (fall & DA_DOWN) u->s.body |= ANIM_DOWN;
                if (fall & DA_RISE) u->s.body |= ANIM_RISE;
            }
        }
    }
    /* the lag (0x10032cbe): 0.2 new + 0.8 old, held to 0x24 ticks */
    float lag = (float)m->now_clock - (float)clk;   /* ticks behind: a joiner runs on the master's clock */
    if (lag < 0) lag = 0;
    m->lag = m->lag == 0 ? lag : lag * 0.2f + m->lag * 0.8f;
    if (m->lag > (float)DA_MS) m->lag = DA_MS;
    float r = u->s.heading * 3.14159265f / 180.0f;
    float nx = u->s.x + sinf(r) * u->s.speed * m->lag, nz = u->s.z + cosf(r) * u->s.speed * m->lag;
    if (u->s.y - u->s.stand - ground(m, nx, nz) < 60.0f) { u->s.x = nx; u->s.z = nz; }
    if (has_life) take_damage_levels(&u->cb, b + DA_LIFE + 4);
    int state = flags & 0xf;
    if ((state == 4 || state == 5) && !v->dead_seen) {
        v->dead_seen = 1;
        u->cb.dead = 1;
        say_death(m, wi, v->attacker);
    }
}

static void take_we(mp *m, const unsigned char *b, int len, int from)
{
    if (len < WE_BASE) return;
    int wi = b[2];
    if (!owns_vehicle(m, wi, from)) return;
    const mpv *v = &m->v[wi];
    if (m->regeneration && v->slot >= 0 && (len != WE_REGEN_BYTES || (unsigned)g32(b + WE_LIFE) != v->life))
        return;
    if (len >= WE_BASE + AIM_BYTES) take_aim(&m->v[wi], b + WE_BASE);
    combatant *c = &m->us->u[m->v[wi].unit].cb;
    int mask = g16(b + 3);
    m->nwe++;
    for (int k = 0; k < WE_SLOTS && k < c->gr.nweapons; k++, mask >>= 1)
        if ((mask & 1) && c->state[k] >= 0) {   /* +0x4fc = k, the weapon's +8 = 2 (0x10033ec2) */
            int t = c->gr.weapon[k].type;
            c->sel = k;
            c->state[k] = 2;
            c->left[k] = t >= 0 && t < GEAR_WEAPON_TYPES ? gear_weapon_stat[t].burst : 1;
            c->timer[k] = 0;
            c->fire_lock[k] = len >= WE_BASE + AIM_BYTES + 2 * WE_SLOTS ?
                decode_lock(m, g16(b + WE_BASE + AIM_BYTES + 2 * k)) : -1;
        }
}

static void take_dm(mp *m, const unsigned char *b, int len, int from)
{
    if (len < 0x16) return;
    int wi = b[2];
    if (!owns_vehicle(m, wi, from)) return;
    mpv *v = &m->v[wi];
    if (m->regeneration && v->slot >= 0) return;
    int att = g16(b + 3);
    v->attacker = att < m->nv ? att : -1;
    take_damage_levels(&m->us->u[v->unit].cb, b + 5);
}

static void take_ki(mp *m, const unsigned char *b, int len, int from)
{
    /* A delayed snapshot cannot erase a kill from the victim's round totals. */
    if (m->regeneration) {
        if (len != 3 + 2 * m->nv) return;
        int victim = b[2];
        if (!owns_vehicle(m, victim, from)) return;
        for (int k = 0; k < m->nv; k++) {
            int deaths = g16(b + 3 + 2 * k);
            if (deaths > m->deaths[k][victim]) m->deaths[k][victim] = (unsigned short)deaths;
        }
    } else {
        int slot = slot_of_id(m, from);
        if (len < 0xc || slot < 0) return;
        int victim = m->base + slot;
        for (int k = 0; k < m->nplayers; k++) {
            unsigned short *deaths = &m->deaths[m->base + k][victim];
            if (b[2 + k] > *deaths) *deaths = b[2 + k];
        }
    }
}

static void take_mine_contact(mp *m, int from, int index)
{
    int slot = slot_of_id(m, from);
    if (slot < 0 || slot == m->me_slot || !m->started || index >= m->st->n ||
        !m->st->s[index].mine || m->st->s[index].dead || !m->us->mine_trigger) return;
    int mover = m->v[m->base + slot].unit;
    if (mover >= 0) m->us->mine_trigger(m->us->mine_ctx, index, mover);
}

static void take_wreck(mp *m, const unsigned char *b, int len)
{
    int index = g16(b + 2);
    if (index >= m->st->n || m->st->s[index].dead) return;
    if (len == 5 && b[4] && m->st->s[index].mine && m->us->mine_trigger) {
        int wire = b[4] - 1;
        int mover = wire < m->nv ? m->v[wire].unit : -1;
        m->us->mine_trigger(m->us->mine_ctx, index, mover);
    } else structures_damage(m->st, m->w, index, m->st->s[index].hp, -1);
}

static void take_goals(mp *m, const unsigned char *b, int len)
{
    if (!m->goals || len < GOALS_HEADER) return;
    objectives *o = m->goals;
    int g = b[2], n = b[8], state = b[7];
    unsigned seq = (unsigned)g32(b + 3);
    if (g >= m->groups || !(o->network_groups & (1u << g)) || n != o->m->mtbl[g].nobj ||
        len != GOALS_HEADER + n || seq <= m->goal_seq[g] ||
        (state && (state < GROUP_WON || state > GROUP_TIMEOUT))) return;
    m->goal_seq[g] = seq;
    if (state && state != o->gstate[g]) o->gend[g] = m->now_clock / 0xb5;
    o->gstate[g] = state;
    if (g == m->us->pgroup && state) m->goals_finished = 1;
    for (int k = 0; k < n; k++) {
        obj_state *s = &o->st[g][k];
        int value = b[GOALS_HEADER + k] & 15;
        if (value != OBJ_PENDING && value != OBJ_DONE && value != OBJ_FAILED && value != OBJ_FAILED_AI) continue;
        s->visible = b[GOALS_HEADER + k] >> 4 & 1;
        if (value == s->state) continue;
        s->state = value;
        if (m->goal_ops->announce && (value == OBJ_DONE || value == OBJ_FAILED))
            m->goal_ops->announce(m->goal_ops->ctx, g, k, value);
    }
}

static void dispatch(mp *m, int from, const unsigned char *b, int len, int *clock_out)
{
    if (len < 2) return;
    char t[3] = {(char)b[0], (char)b[1], 0};
    if (!strcmp(t, "DA")) take_da(m, b, len, from, clock_out);
    else if (!strcmp(t, "WE")) take_we(m, b, len, from);
    else if (!strcmp(t, "DM")) take_dm(m, b, len, from);
    else if (!strcmp(t, "KI")) take_ki(m, b, len, from);
    else if (!strcmp(t, "RP") && m->regeneration && from == 1 && !net_is_host(m->n) && len == REGEN_BYTES)
        take_regeneration(m, b);
    else if (!strcmp(t, "RQ") && m->regeneration && net_is_host(m->n) && len == 6) {
        int slot = slot_of_id(m, from);
        if (slot >= 0 && (unsigned)g32(b + 2) == m->v[m->base + slot].life)
            m->v[m->base + slot].wants_replacement = 1;
    }
    else if (!strcmp(t, "MO") && from == 1 && !net_is_host(m->n)) take_goals(m, b, len);
    else if (!strcmp(t, "SX") && from == 1 && !net_is_host(m->n) && m->st && (len == 4 || len == 5))
        take_wreck(m, b, len);
    else if (!strcmp(t, "MC") && net_is_host(m->n) && m->st && len == 4)
        take_mine_contact(m, from, g16(b + 2));
    else if (!strcmp(t, "CH")) {
        int slot = slot_of_id(m, from);
        if (slot >= 0 && len >= 4 && len <= CHAT_BYTES + 3 && b[2] && b[len - 1] == 0)
            chat_line(m, m->pl[slot].name, (const char *)b + 2);
    }
    else if (!strcmp(t, "GO") && len >= 2) {
        int s = slot_of_id(m, from);
        if (net_is_host(m->n)) { if (s >= 0) m->go_in[s] = 1; }
        else if (from == 1) m->started = 1;   /* the master's go */
    } else if (!strcmp(t, "EG") && (!m->groups || from == 1)) {
        /* Reliable datagrams can arrive out of order. A final EG announces that a result is on its way. */
        if (m->goals && !m->goals_finished && len == 3 && b[2] == 'R') m->result_wait = net_ms();
        else m->ended = 1;
    }
}

void mp_frame(mp *m, int sim_clock, int *clock_out, const sim_control *player)
{
    m->now_clock = sim_clock;
    net_poll(m->n);
    unsigned char b[NET_MAX_MSG];
    int from, l;
    while ((l = net_recv(m->n, &from, b, sizeof b)) >= 0) {
        if (m->round_number) {
            if (l < 2 || b[0] != '@' || b[1] != m->round_number) continue;
            dispatch(m, from, b + 2, l - 2, clock_out);
        } else dispatch(m, from, b, l, clock_out);
    }
    if (net_started(m->n) < 0) m->ended = 1;
    unsigned now = net_ms();
    if (m->result_wait && (m->goals_finished || now - m->result_wait >= RESULT_WAIT_MS)) m->ended = 1;
    if (!m->started) {
        if (m->ended) return;
        /* 0x10035673 / 0x100356ce: a joiner says GO to the master (again until answered); the master, once all are
         * in, says GO to everyone and starts */
        if (now - m->opened_at >= GO_TIMEOUT_MS) {
            say(m, "The mission could not start because a player stopped responding.");
            mp_end(m);
            m->ended = 1;  /* A template guest cannot end the host's round, so leave locally. */
            return;
        }
        if (net_is_host(m->n)) {
            m->go_in[m->me_slot] = 1;
            int all = 1;
            net_player present[NET_MAX_PLAYERS];
            int n = net_players(m->n, present);
            /* Keep the original slot assignments when a peer leaves during loading. */
            for (int k = 0; k < n; k++) {
                int slot = slot_of_id(m, present[k].id);
                if (slot >= 0 && !m->go_in[slot]) all = 0;
            }
            if (all) {
                unsigned char g[2] = {'G', 'O'};
                if (!mp_send(m, 0, 1, g, 2)) m->started = 1;
            }
        } else if (now - m->last_go > 500) {
            unsigned char g[2] = {'G', 'O'};
            mp_send(m, 1, 1, g, 2);
            m->last_go = now;
        }
        return;
    }
    grant_replacements(m);
    if ((int)(now - m->next_da) >= 0) {
        m->next_da = now + DA_MS;
        for (int i = 0; i < m->nv; i++) {
            if (m->v[i].remote || m->v[i].unit < 0) continue;
            if (i != m->local) {
                units_aim_point(&m->us->u[m->v[i].unit], m->v[i].aim);
                m->v[i].aim_valid = 1;
            }
            send_da(m, i, sim_clock, i == m->local ? player : NULL);
            send_we(m, i);
            if (!m->regeneration || m->v[i].slot < 0) send_dm(m, i);
        }
        send_goals(m);
        send_mine_contacts(m);
        send_pending_scores(m);
        /* the silent ones (0x10031a86: 0x38e ms): hidden and dropped */
        for (int i = 0; i < m->nv; i++) {
            mpv *v = &m->v[i];
            if (!v->remote || v->unit < 0 || v->dropped || v->slot < 0) continue;
            if (now - v->last_ms > DROP_MS * 4) {
                unit *u = &m->us->u[v->unit];
                v->dropped = 1;
                u->placed = 0;
                for (int k = 0; k < u->gm.nparts; k++) world_show_object(m->w, u->obj[k], 0);
                char t[64];
                snprintf(t, sizeof t, "'%s' has left", m->pl[v->slot].name);
                say(m, t);
                if (m->pl[v->slot].id == 1 && !m->result_wait) m->ended = 1;
            }
        }
    }
}

static void mount(void *ctx, int kind, float from[3])
{
    const unit *u = ctx;
    gearmodel_mount(&u->gm, u->s.x, u->s.y, u->s.z, u->s.heading, kind, from);
}

void mp_tick(mp *m, combat_shots *s, const float player_aim[3])
{
    memcpy(m->v[m->local].aim, player_aim, sizeof m->v[m->local].aim);
    m->v[m->local].aim_valid = 1;
    for (int i = 0; i < m->nv; i++) {
        mpv *v = &m->v[i];
        if (v->unit < 0) continue;
        unit *u = &m->us->u[v->unit];
        combatant *c = &u->cb;
        if (!v->remote) {   /* the weapons that started a burst this tick (+0xbf5) */
            for (int k = 0; k < c->gr.nweapons && k < WE_SLOTS; k++) {
                if (!(c->burst_started & (1u << k))) continue;
                v->we |= 1u << k;
                v->we_lock[k] = (unsigned short)encode_lock(m, c->fire_lock[k]);
            }
            c->burst_started = 0;
            continue;
        }
        if (c->dead || v->dropped) continue;
        /* the remote vehicle's bursts go on here (every machine flies every shot) */
        float from[3] = {u->s.x, u->s.y, u->s.z}, to[3];
        if (v->aim_valid) {
            memcpy(to, v->aim, sizeof to);
            units_eye(u, from);
        } else if (u->target >= 0 && u->target < m->us->n && m->us->u[u->target].placed) {
            const unit *t = &m->us->u[u->target];
            to[0] = t->s.x; to[1] = t->s.y - t->s.stand * 0.5f; to[2] = t->s.z;
        } else {
            float r = u->s.heading * 3.14159265f / 180.0f, p = u->s.pitch.cur * 3.14159265f / 180.0f;
            to[0] = u->s.x + sinf(r) * cosf(p) * 150000.0f;
            to[1] = u->s.y + sinf(-p) * 150000.0f;
            to[2] = u->s.z + cosf(r) * cosf(p) * 150000.0f;
        }
        combat_weapons_tick(c, v->unit, 0, from, to, mount, u, s);
    }
}

void mp_killed(mp *m, int victim, int owner)
{
    int wv = wire_of_unit(m, victim), wo = owner >= 0 ? wire_of_unit(m, owner) : -1;
    if (wv < 0 || m->v[wv].remote) return;
    m->v[wv].attacker = wo;
    if (m->regeneration || wv >= m->base) {
        int killer = wo < 0 || (!m->regeneration && wo < m->base) ? wv : wo;
        unsigned short *deaths = &m->deaths[killer][wv];
        unsigned limit = m->regeneration ? USHRT_MAX : UCHAR_MAX;
        if (*deaths < limit) ++*deaths;
        m->v[wv].scores_pending = send_ki(m, wv) != 0;
    }
    say_death(m, wv, wo);
}

void mp_end(mp *m)
{
    if (m->ended || (m->groups && !net_is_host(m->n))) return;
    send_pending_scores(m);
    send_goals(m);
    unsigned char g[3] = {'E', 'G', 'R'};
    if (mp_send(m, 0, 1, g, m->goals_finished ? 3 : 2)) return;
    m->ended = 1;
    for (int i = 0; i < 20; i++) net_poll(m->n);   /* push it out */
}

int mp_ended(const mp *m) { return m->ended; }

static int score_group(const mp *m, int vehicle)
{
    const mpv *v = &m->v[vehicle];
    return v->slot >= 0 ? mp_group(m, v->slot) : m->us->u[v->unit].group;
}

/* 0x10035105: kills of the other groups' vehicles less those of the shooter's own group. */
static int vehicle_score(const mp *m, int vehicle)
{
    int group = score_group(m, vehicle), score = 0;
    for (int i = m->regeneration ? 0 : m->base; i < m->nv; i++) {
        if (m->v[i].unit < 0) continue;
        int kills = m->deaths[vehicle][i];
        score += score_group(m, i) == group ? -kills : kills;
    }
    return score;
}

int mp_score(const mp *m, int slot) { return vehicle_score(m, m->base + slot); }

int mp_enemy_kills(const mp *m, int slot, int local_ai_kills)
{
    int group = mp_group(m, slot), kills = m->regeneration ? 0 : local_ai_kills;
    for (int i = m->regeneration ? 0 : m->base; i < m->nv; i++)
        if (m->v[i].unit >= 0 && score_group(m, i) != group) kills += m->deaths[m->base + slot][i];
    return kills;
}

int mp_score_count(const mp *m) { return m->regeneration ? m->nv : m->nplayers; }

const char *mp_score_entry(const mp *m, int row, int *points)
{
    if (row < 0 || row >= mp_score_count(m)) return NULL;
    int vehicle = row < m->nplayers ? m->base + row : row - m->nplayers;
    const mpv *v = &m->v[vehicle];
    if (v->dropped || v->unit < 0) return NULL;
    const unit *u = &m->us->u[v->unit];
    if (!u->placed || (u->vflags & 0x4800)) return NULL;
    *points = vehicle_score(m, vehicle);
    return v->slot >= 0 ? m->pl[v->slot].name : "Gear";
}

int mp_next_spectator_target(const mp *m, int current)
{
    int wire = wire_of_unit(m, current);
    int start = wire >= m->base ? m->v[wire].slot : m->me_slot;
    for (int step = 1; step <= m->nplayers; step++) {
        int slot = (start + step) % m->nplayers;
        int target = m->v[m->base + slot].unit;
        if (slot == m->me_slot || target < 0 || m->v[m->base + slot].dropped) continue;
        const unit *u = &m->us->u[target];
        if (u->placed && !u->cb.dead) return target;
    }
    return -1;
}

const char *mp_name(const mp *m, int slot) { return slot >= 0 && slot < m->nplayers ? m->pl[slot].name : ""; }

const char *mp_message(mp *m)
{
    if (!m->have_msg) return NULL;
    m->have_msg = 0;
    return m->msg;
}
