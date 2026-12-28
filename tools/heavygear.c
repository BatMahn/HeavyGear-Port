/*
 * heavygear - the port's game: the front end (shell) and, from the briefing's launch button, the mission.
 *   heavygear <game folder>
 *   HG_SCRIPT="..." heavygear <game folder>   no window: runs a script of ';'-separated steps:
 *       c x y (click), d x y (press), m x y (move / release), t text (type), k code (key, Windows code), K l r (the
 *       arrow keys held: Left, Right 0 / 1), S n (go to state n), s file.ppm (screenshot),
 *       w ms (let simulated time pass), z ms (tick the front end in real time for network tests)
 *   HG_MISSION=m01_scn1 / HG_MOVIE=ZL_CUT01   straight into a mission / play a cutscene first
 * In a mission: the player's gear (1-9 / 0 throttle, Left / Right turn, W skates, S stands, mouse drag looks; Ctrl+`
 * free camera, Ctrl+L renderer, F11 HUD). GAMEKEY.MAP's F1 is the mission channel, F2-F7 select squad mates and
 * F12 shows objectives or multiplayer scores. Esc opens the sim's main menu
 * (src/escmenu.h: abort, flee), Ctrl+F12 a success (the mission ends by itself when its objectives decide it).
 */
#include "../src/escmenu.h"
#include "../src/fsutil.h"
#include "../src/hgprj.h"
#include "../src/hud.h"
#include "../src/sim.h"
#include "../src/player.h"
#include "../src/audio.h"
#include "../src/front.h"
#include "../src/gamefolder.h"
#include "../src/shell.h"
#include "../src/shp.h"
#include "../src/bytes.h"
#include "../src/movie.h"
#include "../src/world.h"
#include "../src/raster_gpu.h"
#include "../src/units.h"
#include "../src/views.h"
#include "../src/input.h"
#include "../src/controller.h"
#include "../src/keymap.h"
#include "../src/radar.h"
#include "../src/structures.h"
#include "../src/objectives.h"
#include "../src/radio.h"
#include "../src/sfx.h"
#include "../src/effects.h"
#include "../src/particles.h"
#include "../src/squad.h"
#include "../src/brf.h"
#include "../src/gear_tables.h"
#include "../src/hgrand.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <ctype.h>
#include <math.h>
#include "../src/mp.h"
#include "../src/net.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* multiplayer (src/mp.h): the session, set up before the mission (HG_NET_HOST / HG_NET_JOIN), and its sim side */
static net *netg;
static mp *mpg;
static char mp_results[1024];   /* the scores, for B39 */
static int mp_outcome;

static void write_ppm(const char *path, const uint32_t *px, int w, int h)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        unsigned char rgb[3] = {(unsigned char)(px[i] >> 16), (unsigned char)(px[i] >> 8), (unsigned char)px[i]};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static void load_skygnd(world *w, const char *game)
{
    char p[1200];
    int own = !fs_find_ci(game, "Patch", p, sizeof p);
    const char *base = SDL_GetBasePath();
    int ok = -1;
    if (own && !fs_find_ci(game, "SKYGND.PAR", p, sizeof p)) ok = world_set_skygnd(w, p);
    if (ok) { snprintf(p, sizeof p, "%sgamedata/patch12/SKYGND.PAR", base ? base : ""); ok = world_set_skygnd(w, p); }
    if (ok) ok = world_set_skygnd(w, "gamedata/patch12/SKYGND.PAR");
    if (ok && !fs_find_ci(game, "SKYGND.PAR", p, sizeof p)) world_set_skygnd(w, p);
}

/* the shots' world: the mission's units (the player's gear among them), its structures (ids from STRUCT_ID) and
 * the ground */
#define STATIC_ID 20000   /* another mission object (rocks, walls ...): it stops the shot, like the ground */
typedef struct {
    world *w;
    units *us;
    structures *st;
    objectives *obj;
    const float *player_aim;
    const combat_shots *shots;
    int missile_warning_until;
    int particle_clock;
    int deflected_target, deflected_until;
} battle;

static int snd_cockpit = 1, snd_player = -1;
static hg_controller_layout stick_layout = {.rudder = -1, .throttle = -1};
static int struct_down = -1;   /* the structure the shot just brought down (for its explosion) */
static int struct_boom = 0x32; /* its explosion effect */
/* the visible effects (src/effects.h): world objects for the pool */
static effects fx;
static battle *fx_battle;
static int fx_add(void *ctx, const char *model) { return world_add_effect((world *)ctx, model); }
static void fx_set(void *ctx, int h, int on, float x, float y, float z, float age, int seq) { world_set_effect((world *)ctx, h, on, x, y, z, age, seq); }
/* start an effect and, if it started, its sound there (0x1001b3a1: +8 > 0, the chance +0xc) - quiet in the cockpit
 * view unless `loud` */
static int fx_play(int e, float x, float y, float z, int follow, int loud)
{
    if (!effects_start(&fx, e, x, y, z, follow)) return 0;
    if (gear_effect[e].gate <= 0 || !gear_effect[e].sound[0]) return 1;
    if (gear_effect[e].chance != -1 && hg_rand(100) >= gear_effect[e].chance) return 1;
    sfx_at(gear_effect[e].sound, x, y, z, snd_cockpit && !loud, 0x32);
    return 1;
}

static float fx_ground(void *ctx, float x, float z) { int found; return world_ground_height((world *)ctx, x, z, &found); }
static float fx_radius(void *ctx, int h, float centre[3]) { return world_object_radius((world *)ctx, h, centre); }
static void fx_turn(void *ctx, int h, const float m[9]) { world_set_object_matrix((world *)ctx, h, m); }

static void on_killed(void *ctx, int victim, int owner);
static void mate_reply(radio *rd, int slot, int voice, int line);

static int battle_group(const battle *b, int owner)
{
    if (owner < 0 || owner >= b->us->n) return -1;
    const unit *u = &b->us->u[owner];
    return u->player ? b->us->pgroup : u->group;
}

/* an explosion's harm (0x1001c75c: each vehicle whose origin is within its size (+0x53c, a gear's standing height)
 * and the radius takes power on zones 2..6 and a quarter on the head, as a shot of multiplier 0.1, chip 0, mode 1;
 * 0x1001c96a: each structure whose bounding sphere the radius reaches takes the power) */
static void fx_splash(void *ctx, int owner, float x, float y, float z, float radius, float power, int vehicles)
{
    (void)ctx;
    battle *b = fx_battle;
    if (!b) return;
    unsigned p = (unsigned)(int)power;   /* __ftol */
    for (int i = b->us->n - 1; vehicles && i >= 0; i--) {
        unit *u = &b->us->u[i];
        if (u->cb.dead || (mpg && mp_remote(mpg, i))) continue;
        float dx = u->s.x - x, dy = u->s.y - y, dz = u->s.z - z;
        if (SDL_sqrtf(dx * dx + dy * dy + dz * dz) >= u->gm.stand + radius) continue;
        int killed = 0;
        for (int zn = 2; zn <= 6 && !killed; zn++) killed = combat_damage_raw(&u->cb, (int)p, 0.1f, 0, 1, zn);
        if (!killed) killed = combat_damage_raw(&u->cb, (int)(p >> 2), 0.1f, 0, 1, 1);
        if (killed) on_killed(b, i, owner);
    }
    for (int i = mp_structure_authority(mpg) ? b->st->n - 1 : -1; i >= 0; i--) {
        if (b->st->s[i].dead) continue;
        /* 0x10003dce: the model's centre and radius. */
        float c[3];
        float r = world_object_sphere(b->w, b->st->s[i].inst, c);
        if (r < 0) continue;
        float dx = c[0] - x, dy = c[1] - y, dz = c[2] - z;
        if (SDL_sqrtf(dx * dx + dy * dy + dz * dz) >= r + radius) continue;
        if (structures_damage(b->st, b->w, i, (int)power, battle_group(b, owner))) {
            int was = fx.owner;
            fx.owner = owner;
            if (fx_play(b->st->s[i].boom, c[0], c[1], c[2], -1, 0) && b->st->s[i].boom == 0x24)
                world_add_light(b->w, c[0], c[1], c[2], gear_effect[0x24].gate);
            fx.owner = was;
        }
    }
}

static int fx_vehicle_yaw(void *ctx, int u, float *deg)
{
    (void)ctx;
    if (!fx_battle || u < 0 || u >= fx_battle->us->n || fx_battle->us->u[u].cb.dead) return 0;
    *deg = fx_battle->us->u[u].s.heading;
    return 1;
}
static int fx_vehicle_pos(void *ctx, int u, float p[3])
{
    (void)ctx;
    if (!fx_battle || u < 0 || u >= fx_battle->us->n || fx_battle->us->u[u].cb.dead) return 0;
    const unit *v = &fx_battle->us->u[u];
    p[0] = v->s.x; p[1] = v->s.y; p[2] = v->s.z;
    return 1;
}
/* the debriefing's statistics: HGSHELL 0x100e27c9's lines from the sim's counters (0x1028cae0, written to HGCAR.CFG):
 * Vehicle Kills the player's kills of side-1 vehicles of kinds 1, 2, 3, 4, 5, 8, 10 (+0x48..; 0x10059e9d), Hit Rate
 * its shots striking side-1 vehicles (+0x15, 0x100191d7) x 100 / its shots (+0x13, at least 1; held to 100), Hits
 * Taken every shot striking its vehicle (+0x1b), Squad-mate Kills the kills of side-1 vehicles of kinds 1, 2, 3, 8,
 * 10 by the squad's slots 1 and 2 (+0x8a..), Squad-mates Killed those two slots' deaths (+0x142 / +0x144) */
static struct { int kills, shots, hits, taken, mate_kills; } mission_stats;
static int stat_mates_lost, stat_slot_lost[3];
static char stat_objectives[2048];
static debrief_in stat_result;   /* the debriefing's score input (hgmsn.cfg's objectives, HGCAR +0x48.. / +0x1e) */

static int battle_hit(void *ctx, int owner, const float p0[3], const float p1[3], float *t, int *zone)
{
    battle *b = ctx;
    float ts = 2;
    int v = units_hit(b->us, b->w, owner, p0, p1, t, zone);
    int s = structures_hit(b->st, b->w, p0, p1, &ts);
    if (s >= 0 && (v < 0 || ts < *t)) { *t = ts; *zone = 0; v = STRUCT_ID + s; }
    /* every other object stops shots by its polygons: the scene test (0x100229d9, unless the shot has 0x8000) walks
     * every scene object and its children, skipping only the firer's own vehicle (flag 0x100 with +0x24 = the
     * firer) and hidden ones (+0 & 0x800; 0x10022beb), polygon-tested (0x10022beb / 0x10023199); a step shorter
     * than 0x100eb4f8 tests the ground alone (0x10022890). The structures are tested by structures_hit, the ground
     * by battle_ground */
    float to = 2;
    int o = world_ray(b->w, p0, p1, &to);
    if (o >= 0 && (v < 0 || to < *t)) { *t = to; *zone = 0; v = STATIC_ID + o; }
    return v;
}

static float battle_ground(void *ctx, float x, float z)
{
    int f;
    float h = world_ground_height(((battle *)ctx)->w, x, z, &f);
    return f ? h : -1e9f;
}

static int battle_ground_hit(void *ctx, const float from[3], const float to[3], float *nearest)
{
    if (*nearest > 0 && from[1] < battle_ground(ctx, from[0], from[2])) {
        *nearest = 0;
        return 1;
    }
    return world_ground_segment(((battle *)ctx)->w, from, to, nearest);
}

static combatant *battle_victim(void *ctx, int id)
{
    battle *b = ctx;
    if (mpg && mp_remote(mpg, id)) return NULL;   /* its damage is its own machine's (0x1005ab68), told by DM */
    return id >= 0 && id < b->us->n ? &b->us->u[id].cb : NULL;
}

static void battle_hit_other(void *ctx, int id, int owner, int power)
{
    battle *b = ctx;
    if (mp_structure_authority(mpg) && id >= STRUCT_ID && id < STATIC_ID &&
        structures_damage(b->st, b->w, id - STRUCT_ID, power, battle_group(b, owner))) {
        struct_down = id;
        struct_boom = b->st->s[id - STRUCT_ID].boom;
    }
}

/* 0x10058a63: detonate the GT attached to the mine at its original position, then swap it for the wreck. */
static void battle_trigger_mine(void *ctx, int target, int mover)
{
    battle *b = ctx;
    int object = b->st->s[target].inst, effect = b->st->s[target].boom;
    float x, y, z, sine, cosine;
    if (world_object_pose(b->w, object, &x, &y, &z, &sine, &cosine)) return;
    if (!structures_damage(b->st, b->w, target, b->st->s[target].hp, -1)) return;
    mp_mine_contact(mpg, target, mover);
    if (world_mission(b->w)->tgt[target].hp >= 0) return;   /* contact only plays the explicitly configured effect */
    int owner = fx.owner;
    fx.owner = mover;
    if (fx_play(effect, x, y, z, -1, 0) && effect == 0x24)
        world_add_light(b->w, x, y, z, gear_effect[effect].gate);
    fx.owner = owner;
}

static int battle_target_pos(void *ctx, int id, float out[3])
{
    battle *b = ctx;
    if (id >= STRUCT_ID && id < STRUCT_ID + b->st->n) {
        int index = id - STRUCT_ID;
        return !b->st->s[index].dead && world_object_sphere(b->w, b->st->s[index].inst, out) >= 0;
    }
    if (id < 0 || id >= b->us->n || b->us->u[id].cb.dead || !b->us->u[id].placed) return 0;
    const unit *u = &b->us->u[id];
    out[0] = u->s.x; out[1] = u->s.y; out[2] = u->s.z;   /* the vehicle's position (+0x54), as the original aims */
    return 1;
}

static void battle_hit_vehicle(void *ctx, int id, int owner)
{
    battle *b = ctx;
    if (id < 0 || id >= b->us->n || owner < 0 || owner >= b->us->n) return;
    const unit *o = &b->us->u[owner];
    b->us->u[id].hit_group = battle_group(b, owner) + 1;
    if (o->player && b->us->u[id].side == 1) mission_stats.hits++;
}

/* the objectives' view of the sim */
static int ob_vehicle_dead(void *ctx, int gps)
{
    battle *b = ctx;
    int i = units_by_gps(b->us, gps);
    if (i < 0) return 0;
    if (mpg && gps < -3) return mp_unit_out(mpg, i);
    return b->us->u[i].cb.dead;
}

static int ob_vehicle_at(void *ctx, int gps, float *x, float *y, float *z, int *flat, int *dead)
{
    battle *b = ctx;
    int i = units_by_gps(b->us, gps);
    if (i < 0) return 0;
    const unit *u = &b->us->u[i];
    *x = u->s.x; *y = u->s.y; *z = u->s.z;
    *flat = u->gm.vclass == 5 || u->gm.vclass == 8;   /* 0x10066eeb */
    *dead = u->cb.dead;
    return 1;
}

static int ob_structure_at(void *ctx, int tgt, float *x, float *y, float *z)
{
    battle *b = ctx;
    float sn, cs;
    if (tgt < 0 || tgt >= b->st->n) return 0;
    return world_object_pose(b->w, b->st->s[tgt].inst, x, y, z, &sn, &cs) >= 0;
}

static int ob_structure_dead(void *ctx, int tgt)
{
    battle *b = ctx;
    return tgt >= 0 && tgt < b->st->n && b->st->s[tgt].dead;
}

static int ob_leader(void *ctx, int group, float *x, float *y, float *z, int *flat)
{
    battle *b = ctx;
    int i = units_leader(b->us, group);
    if (i < 0) return 0;
    const unit *u = &b->us->u[i];
    *x = u->s.x; *y = u->s.y; *z = u->s.z;
    *flat = u->gm.vclass == 5 || u->gm.vclass == 8;   /* 0x10066eeb */
    return 1;
}

static int ob_hit_by(void *ctx, int kind, int index, int group)
{
    battle *b = ctx;
    int *hit;
    if (kind == OBJT_VEHICLE) {
        int i = units_by_gps(b->us, index);
        if (i < 0) return 0;
        hit = &b->us->u[i].hit_group;
    } else if (kind == OBJT_STRUCTURE && index >= 0 && index < b->st->n) {
        hit = &b->st->s[index].hit_group;
    } else return 0;
    if (*hit != group + 1) return 0;
    *hit = 0;
    return 1;
}

static int ob_contact_seen(void *ctx, int kind, int index, int group)
{
    const battle *b = ctx;
    if (kind == OBJT_VEHICLE) index = units_by_gps(b->us, index);
    return units_contact_seen(b->us, group, kind, index);
}

/* the sim's voices (src/radio.h): sounds from the archive, "WAV" (the language variant, WAVX, first) */
typedef struct { hg_archive *a; hg_wave wave; int voice; } voices;

static int voice_load(hg_archive *a, const char *name, hg_wave *w)
{
    size_t len;
    uint8_t *d = hga_load(a, name, "WAV", &len, NULL);
    int r = d ? wave_parse(d, len, w) : -1;
    free(d);
    return r;
}

static int voice_exists(void *ctx, const char *name)
{
    hg_wave w;
    if (voice_load(((voices *)ctx)->a, name, &w)) return 0;
    wave_free(&w);
    return 1;
}

static int voice_start(void *ctx, const char *name)
{
    sound_reg_id(name);
    voices *v = ctx;
    audio_stop(v->voice);
    v->voice = 0;
    wave_free(&v->wave);
    if (voice_load(v->a, name, &v->wave)) {
        fprintf(stderr, "voice %s: not found\n", name);
        return 0;
    }
    /* 0x10016f28: at the voices' level (0x10108c28, hgsnd.cfg); a level of 0 turns the voices off (flag 2) */
    int lv = audio_level(SNDCFG_VOICE), db = audio_level_db(0, lv);
    if (lv <= 0 || db < -6000) return 0;
    v->voice = audio_play(&v->wave, audio_db(db > 0 ? 0 : db), 0);
    if (v->voice) fprintf(stderr, "voice %s\n", name);
    return v->voice;
}

/* 0x1006a7a6: the line's .sfl read whole as it is queued (its handle; the queue only holds it) */
static int voice_sfl(void *ctx, const char *name)
{
    (void)ctx;
    size_t len = 0;
    uint8_t *d = audio_sfl_load(name, &len);
    free(d);
    return d != NULL;
}

static void laser_sound(void *ctx, int on) { (void)ctx; sfx_laser_loop(on); }

static int voice_busy(void *ctx, int h) { (void)ctx; return audio_playing(h); }

/* the faction's letter in a voice name (0x10067cfc / 0x100680d0): a name holding "avon" gets 's' as its fourth
 * letter for a South player, one holding "avos" 'n' for a North one */
static void voice_side(char *name, int faction)
{
    if (strlen(name) < 4) return;
    if (faction == 1 && strstr(name, "avon")) name[3] = 's';
    else if (faction == 0 && strstr(name, "avos")) name[3] = 'n';
}

/* the gear computer's reports (0x100176df): subject (0x1010a4a0, 44 per faction) and verdict (0x1010a3e0, 4) */
static const char *const computer_subject[44] = {
    "IRED", "LOWL", "APLT", "IDTR", "SENS", "CAMR", "ENGE", "ENGE", "ARM_", "LEG_", "GDMC", "FIRE", "TORS", "TORL",
    "HEAD", "COCK", "SATL", "WDED", "MGU_", "ACA_", "LAS_", "PAC_", "RGU_", "FGU_", "HG__", "GLA_", "DPA_", "BZK_",
    "MTR_", "ROC_", "SC__", "MIS_", "INCM", "GRPF", "GDED", "TDED", "VDED", "ADED", "EDED", "SATC", "HYDR", "INTW",
    "POWL", "JJET"};
static const char *const computer_verdict[4] = {"DISE", "ENGA", "DAMG", "DEAD"};

static void computer_say(radio *r, int faction, int subject, int verdict)
{
    char a[16], b[16] = "";
    const char *f = faction ? "AVOS" : "AVON";
    snprintf(a, sizeof a, "%s%s", f, computer_subject[subject]);
    if (verdict >= 0) snprintf(b, sizeof b, "%s%s", f, computer_verdict[verdict]);
    radio_say(r, a, b);
}

static int player_faction;   /* the player gear's +0x613 (its GDF block's +0x2c): 0 North, 1 South */

/* the player's gear's computer (only once it is running, state 2: 0x1005b5c6 checks +0x4f0) */
static int player_active;

static void player_report(void *ctx, int subject, int verdict)
{
    if (player_active && subject >= 0 && subject < 44) computer_say(ctx, player_faction, subject, verdict);
}

/* the original speaks the objective's voice for the player's group's objectives, once each (0x1028fc60);
 * 0x10067cfc builds "<text> completed / failed" for visible ones but never shows it (logged here only) */
static char hud_msg[96];
static Uint64 hud_msg_at;
static long *g_sim_ticks;     /* the sim's clock for the radio's texts */
static long hud_msg_until;    /* a radio text shows until this tick (0x10016f28: 0x712 ticks) */

static void display_message(const char *message, Uint64 frame_time)
{
    snprintf(hud_msg, sizeof hud_msg, "%s", message);
    hud_msg_at = frame_time;
    hud_msg_until = 0;
}

/* the voices off (0x10016f28: the voices' level 0, hgsnd flag 2): the radio shows its texts in the message bar */
static int radio_voices_off(void *ctx) { (void)ctx; return audio_level(SNDCFG_VOICE) <= 0; }
static int radio_clock(void *ctx) { (void)ctx; return g_sim_ticks ? (int)*g_sim_ticks : 0; }
static void radio_show(void *ctx, const char *text, int ticks)
{
    (void)ctx;
    snprintf(hud_msg, sizeof hud_msg, "%s", text);
    hud_msg_at = 0;
    hud_msg_until = (g_sim_ticks ? *g_sim_ticks : 0) + ticks;
}
static radio *ob_radio;

static void ob_announce(void *ctx, int group, int k, int state)
{
    battle *b = ctx;
    const mission *m = world_mission(b->w);
    int local_group = b->obj->network_groups ? b->us->pgroup : 0;
    if (group != local_group || k < 0 || k >= m->mtbl[group].nobj) return;
    obj_state *entry = &b->obj->st[group][k];
    if (entry->announced || (state != OBJ_DONE && state != OBJ_FAILED)) return;
    entry->announced = 1;
    const mission_objective *o = &m->mtbl[group].obj[k];
    if (o->visible && o->text[0] && o->text[0] != ' ') {
        fprintf(stderr, "%s %s\n", o->text, state == OBJ_DONE ? "completed" : "failed");
    }
    char name[16];
    snprintf(name, sizeof name, "%s", state == OBJ_DONE ? o->ok_voice : o->fail_voice);
    voice_side(name, player_faction);
    if (ob_radio && name[0]) radio_say(ob_radio, name, NULL);
}

/* the shots' sounds: a shot's sound leaves with it (0x100ba550: the player's own flat in the cockpit, others placed
 * and 10 dB down in the cockpit view); where it strikes, its effect's sound (0x1001b3a1) */


static void snd_fire(void *ctx, int owner, int type, const float at[3])
{
    battle *b = ctx;
    if (owner == snd_player) mission_stats.shots++;
    const gear_weapon_stats *st = &gear_weapon_stat[type];
    if ((type == 27 || type == 41 || type == 42) && snd_player >= 0 && b->us->ticks >= b->missile_warning_until &&
        (b->us->u[snd_player].cb.gr.pilot & PILOT_BIT(PILOT_MISSILE_WARNING))) {
        for (int i = 0; i < COMBAT_MAX_SHOTS; i++) {
            const combat_shot *p = &b->shots->shot[i];
            if (!p->active || p->serial != b->shots->serial || p->target != snd_player) continue;
            if (ob_radio) computer_say(ob_radio, b->us->u[snd_player].gm.faction == 1, 32, -1);
            b->missile_warning_until = b->us->ticks + 1086;   /* 0x100bbc3a */
            break;
        }
    }
    /* the muzzle flash (0x100ba550: the weapon's +0x18), hung on the firer's weapon (0x100bd13f) */
    if (st->flash > 0 && st->flash < GEAR_EFFECTS)
        world_muzzle_flash(b->w, at, gear_effect[st->flash].life);
    effects_start_on(&fx, st->flash, at[0], at[1], at[2], owner);
    if (!(st->flags & 3) || !st->sound[0]) return;
    if (owner == snd_player && snd_cockpit) sfx_flat(st->sound, 0, 0, st->flags & 2 ? 0x432 : 0x32);
    else sfx_at(st->sound, at[0], at[1], at[2], snd_cockpit, st->flags & 2 ? 0x432 : 0x32);
}

/* the particle engine (src/particles.c) */
static particles *parts;

static void beam_particles(void *ctx, int slot, const combat_shot *p)
{
    if (!parts) return;
    const battle *b = ctx;
    float pts[16][3];
    const float from[3] = {p->x, p->y, p->z};
    for (int k = 0; k < 16; k++)
        for (int c = 0; c < 3; c++) pts[k][c] = from[c] + (p->end[c] - from[c]) * (float)k / 15.0f;
    if (p->age == 1) {
        const gear_weapon_stats *st = &gear_weapon_stat[p->type];
        particles_beam(parts, b->particle_clock, slot, st->kind, st->life, (const float (*)[3])pts);
    } else particles_beam_points(parts, slot, (const float (*)[3])pts);
}

/* the shells' pools (0x100bb425 / 0x100bd1e7) and what a bouncing shell struck (its object's +2: a structure is a GT
 * object, 0x200; another object its OBJ's +0x34) */
static int pool_cap(void *ctx, int kind) { return world_shot_capacity((world *)ctx, kind); }
static float pool_radius(void *ctx, int kind) { return world_shot_radius((world *)ctx, kind); }
static unsigned pool_obj_flags(void *ctx, int id)
{
    if (id >= STATIC_ID) return world_object_flags((world *)ctx, id - STATIC_ID);
    return id >= STRUCT_ID ? 0x200 : 0;
}

/* a bouncing shell's spray off the ground (0x1008514d, by its weapon type) */
static void snd_spray(void *ctx, int owner, int type, const float at[3], const float v[3])
{
    const battle *b = ctx;
    (void)owner;
    if (parts) particles_spray(parts, b->particle_clock, at, v, type);
}

typedef struct { unsigned serial; float at[3]; } particle_trail;

/* Shell trails span the distance travelled between successive particle samples (0x10019f1d / 0x100191d7). */
static void sample_particle_trails(const battle *b, particle_trail previous[COMBAT_MAX_SHOTS], int elapsed)
{
    for (int i = 0; i < b->us->n; i++) {
        unit *u = &b->us->u[i];
        if (u->cb.leg_smoke <= 0) continue;
        u->cb.leg_smoke = SDL_max(0, u->cb.leg_smoke - elapsed);
        if (!u->placed) continue;
        float at[3];
        bool down = (u->s.body & ANIM_DOWN) && units_sole(u, 'l', at);
        const float rise[3] = {0, down ? 400.0f : 5.0f, 0};
        at[0] = u->s.x;
        if (!down) at[1] = u->s.y + 150;
        at[2] = u->s.z;
        particles_damage_smoke(parts, b->particle_clock, i, at, rise);
    }
    for (int i = 0; i < COMBAT_MAX_SHOTS; i++) {
        const combat_shot *p = &b->shots->shot[i];
        if (p->beam || !p->active) { previous[i].serial = 0; continue; }
        float at[3] = {p->x, p->y, p->z};
        if (previous[i].serial != p->serial) {
            previous[i].serial = p->serial;
            memcpy(previous[i].at, at, sizeof at);
            continue;
        }
        float d[3] = {at[0] - previous[i].at[0], at[1] - previous[i].at[1], at[2] - previous[i].at[2]};
        const float *o = previous[i].at;
        int kind = gear_weapon_stat[p->type].kind, smoke40 = (gear_weapon_stat[p->type].sflags & 0x40) != 0;
        int bouncing = p->motion == 3;
        switch (kind) {
        case 0x38: case 0x39: particles_tracer(parts, b->particle_clock, o, d); break;
        case 0x3d: case 0x3e: case 0x42: case 0x43: case 0x44:
            if (smoke40) particles_smoke(parts, b->particle_clock, o, d);
            else particles_missile(parts, b->particle_clock, o, d);
            break;
        case 0x45:
            if (bouncing && smoke40) particles_smoke(parts, b->particle_clock, o, d);
            else particles_missile(parts, b->particle_clock, o, d);
            break;
        case 0x3f:
            particles_missile(parts, b->particle_clock, o, d);
            particles_smoke(parts, b->particle_clock, o, d);
            break;
        case 0x40: case 0x41: particles_smoke(parts, b->particle_clock, o, d); break;
        case 0x46: case 0x47: case 0x48: if (!bouncing) particles_smoke(parts, b->particle_clock, o, d); break;
        }
        memcpy(previous[i].at, at, sizeof at);
    }
}

/* a rail gun's point ending (0x10079f7d: effect 0x49 there) */
static void part_effect(void *ctx, int type, const float at[3])
{
    (void)ctx;
    fx_play(type, at[0], at[1], at[2], -1, 0);
}

/* the particles' sight test (0x100229d9 from the point to the eye): the mission's objects and the vehicles */
static int part_blocked(void *ctx, int emitter, const float a[3], const float b[3])
{
    battle *bt = ctx;
    float t = 2;
    int zone;
    if (world_ray(bt->w, a, b, &t) >= 0) return 1;
    if (structures_hit(bt->st, bt->w, a, b, &t) >= 0) return 1;
    t = 2;
    return units_hit(bt->us, bt->w, emitter, a, b, &t, &zone) >= 0;
}

static const raster_texture *part_texture(void *ctx, const char *name) { return world_texture((world *)ctx, name); }

static void snd_impact(void *ctx, int owner, int type, int victim, int pen, const float at[3])
{
    battle *b = ctx;
    unsigned fl = 0;
    if (victim >= 0 && victim == snd_player) mission_stats.taken++;
    /* a vehicle's own hit sound (0x1005c1f8): pierced, the weapon's +0xc2; deflected, AFXWISTB (the player's: AFXWISTB
     * or AFXWISHR at -20 dB). The player's flat at priority 0x50, others placed at twice their offset, priority 10 */
    if (pen >= 0) {
        const char *hs = pen ? gear_weapon_stat[type].hit_sound : "AFXWISTB";
        if (victim == snd_player) {
            if (pen) sfx_flat(hs, 0, 0, 0x50);
            else sfx_flat(hg_rand(2) ? "AFXWISTB" : "AFXWISHR", -2000, 0, 0x50);
        } else {
            const unit *u = &b->us->u[victim];
            float lx, ly, lz;
            sfx_listener_pos(&lx, &ly, &lz);
            sfx_at(hs, lx - 2 * (lx - u->s.x), ly - 2 * (ly - u->s.y), lz - 2 * (lz - u->s.z), snd_cockpit, 10);
        }
    }
    if (victim >= 0 && victim < b->us->n) {
        fl |= COMBAT_HIT_VEHICLE;
        if (victim == snd_player) fl |= COMBAT_HIT_PLAYER;
        if (owner == snd_player && b->us->u[victim].side == 1 && pen >= 0) {
            b->deflected_target = victim;
            b->deflected_until = pen == 0 && !gear_weapon_stat[type].chip ? b->us->ticks + 200 : 0;
        }
    }
    /* 0x10019f1d: a shell striking an object that is neither a vehicle (0x100) nor a structure (0x200) nor flagged
     * 0x400 is flagged 0x400 (the ground's): every other object and the ground (-1); a bouncing shell's end strikes
     * by its own flags (0x100191d7: -1 when it met the ground, -3 when not) */
    if (victim == -1 || victim >= STATIC_ID) fl |= COMBAT_HIT_GROUND;
    int kind = gear_weapon_stat[type].kind;
    if (owner == snd_player && (fl & COMBAT_HIT_VEHICLE) && (kind == 0x3e || kind == 0x3f))
        stat_result.missile_hits++;
    int e = combat_effect(kind, fl, snd_cockpit);
    /* a structure brought down (0x1001cc6c): its explosion - 0x32, or 0x24 / 0x16 by the GT's flags (0x100c1152) */
    fx.owner = owner;
    if (victim >= STRUCT_ID && victim == struct_down) {
        struct_down = -1;
        if (fx_play(struct_boom, at[0], at[1], at[2], -1, 0) && struct_boom == 0x24)
            world_add_light(b->w, at[0], at[1], at[2], gear_effect[0x24].gate);
    }
    /* the effect, and only if it started its sound; quiet unless the player was struck (0x101316ec is the view, set by
     * 0x1003719d: command 0x14 toggles 0 the cockpit / 1 outside, 3 the camera of 0x1001ca8a) */
    if (e >= 0 && fx_play(e, at[0], at[1] - combat_effect_drop(kind, fl, snd_cockpit), at[2],
                          (fl & COMBAT_HIT_VEHICLE) ? victim : -1, (fl & COMBAT_HIT_PLAYER) != 0) &&
        combat_effect_light(kind, fl, snd_cockpit))   /* its point light: the effect table's +0 its life (0x1001b3a1) */
        world_add_light(b->w, at[0], at[1] - combat_effect_drop(kind, fl, snd_cockpit), at[2], gear_effect[e].gate);
    fx.owner = -2;
}

static void ob_nav_reached(void *ctx, int nav)
{
    (void)ctx; (void)nav;
    sfx_flat("AFXHDSAT", -2500, 0, 0x50);
}

/* the squad's slot n (0x1000edfa: the vehicle of the player's group with +0x10 == n, its slot as units_spawn gives it) */
static int squad_slot(const units *us, int i)
{
    if (snd_player < 0 || i < 0 || i >= us->n || us->u[i].player || us->u[i].group != us->u[snd_player].group) return -1;
    return us->u[i].slot;
}

/* 0x10017566's codes as squad replies (0x100173e1 lines): 1 -> 2, 2 -> 7, 3 -> 3, 4 -> 5, 5 -> 6, 8 / 9 -> 4, 10 -> 1,
 * 0xb -> 9, 0xc -> 8 (7 none) */
static void squad_code(const units *us, int i, int code)
{
    static const int line[13] = {-1, 2, 7, 3, 5, 6, -1, -1, 4, 4, 1, 9, 8};
    if (!ob_radio || i < 0 || i >= us->n || code < 0 || code > 12 || line[code] < 0) return;
    mate_reply(ob_radio, us->u[i].slot, us->u[i].voice, line[code]);
}

static void on_killed(void *ctx, int victim, int owner)
{
    if (victim >= 0 && victim == snd_player) stat_result.deaths++;   /* HGCAR +0x1e (0x10059e9d) */
    if (mpg) mp_killed(mpg, victim, owner);
    battle *b = ctx;
    if (victim < 0 || victim >= b->us->n) return;
    if (snd_player >= 0 && (unsigned)(b->us->u[victim].cb.gr.stealth - b->us->u[snd_player].cb.gr.sensors) >= 6)
        stat_result.elusive_contact = 1;   /* 0x1005a1be */
    /* a vehicle of the group the player leads destroyed (0x10059e9d): its slot says code 5 */
    {
        int l = units_leader(b->us, b->us->u[victim].group);
        if (!b->us->u[victim].player && l >= 0 && b->us->u[l].player) squad_code(b->us, victim, 5);
    }
    int vs = squad_slot(b->us, victim), k = b->us->u[victim].gm.vclass;
    if (vs == 1 || vs == 2) { stat_mates_lost++; stat_slot_lost[vs] = 1; }
    if (owner >= 0 && owner == snd_player) {
        const unit *u = &b->us->u[victim];
        int armor = k == 4 ? 6 : u->cb.gr.crit_type;
        if (armor >= 1 && armor <= 6) stat_result.faction_kills[u->gm.faction == 1][armor]++;
    }
    if (owner < 0 || owner >= b->us->n || b->us->u[victim].side != 1) return;
    int os = squad_slot(b->us, owner);
    if (owner == snd_player && (k == 1 || k == 2 || k == 3 || k == 4 || k == 5 || k == 8 || k == 10)) mission_stats.kills++;
    /* the slots' kills count victims whose record's +0x18 has 0x1400 (0x10059e9d; the GPS's +0x1a) */
    else if ((os == 1 || os == 2) && (b->us->u[victim].vflags & 0x1400) &&
             (k == 1 || k == 2 || k == 3 || k == 8 || k == 10)) mission_stats.mate_kills++;
}

typedef struct { const gearmodel *gm; const sim_gear *g; } mount_ctx;

static void gear_mount(void *ctx, int kind, float from[3])
{
    const mount_ctx *m = ctx;
    gearmodel_mount(m->gm, m->g->x, m->g->y, m->g->z, m->g->heading, kind, from);
}

/* A beam's current ray (0x10018a9c): from the owner's mount. */
static int battle_beam_ray(void *ctx, int owner, int mount_kind, float from[3], float dir[3])
{
    battle *b = ctx;
    if (owner < 0 || owner >= b->us->n || b->us->u[owner].cb.dead) return 0;
    const unit *u = &b->us->u[owner];
    from[0] = u->s.x; from[1] = u->s.y; from[2] = u->s.z;
    gearmodel_mount(&u->gm, u->s.x, u->s.y, u->s.z, u->s.heading, mount_kind, from);
    /* Beams follow the current aiming ray (0x10018a9c -> 0x100bcf44). */
    float aim[3];
    if (u->player) memcpy(aim, b->player_aim, sizeof aim);
    else if (!u->remote) units_aim_point(u, aim);
    else if (!mp_remote_aim(mpg, owner, aim)) memcpy(aim, from, sizeof aim);
    for (int i = 0; i < 3; i++) dir[i] = aim[i] - from[i];
    return 1;
}

/* the ground's height for the track view (0x1003714c's 0x1002275d) */
static float battle_ground_h(void *ctx, float x, float z)
{
    int found;
    return world_ground_height((const world *)ctx, x, z, &found);
}

/* the ground under the player's gear with its polygon's normal (0x10022591) */
static float ground_n_at(void *ctx, float x, float z, float n[3])
{
    int found;
    return world_ground_height_n((const world *)ctx, x, z, &found, n);
}

/* the HUD's targeting (0x100af750 for the player, 0x100afe82 its test): the sim's INPUTW.MAP: T / Shift+T advance /
 * previous target (any side, filter 8), Y / Shift+Y the next / previous enemy (0x40008: side 1), F / Shift+F friendly
 * (0x20008: side 0), E the nearest enemy (0x100b0f74), Q the one under the reticle. The target is the vehicle's
 * +0xec (0x1000: none). From none the search starts at vehicle 0 going forward, else one past the current one, in
 * table order, wrapping through the structures' table. A vehicle is taken when it isn't the player, powered down
 * (0x10), destroyed (6) or 0x800, has
 * 0x1400 (its GPS +0x1a), its side passes the filter, it is within 175000 (0x10103758) unless 0x1000, and a
 * stealth k over the player's sensors (0..4) keeps it within {750, 500, 300, 150}[k - 1] x 100. None found: the
 * target stays. */
static const mission *tgt_msn;   /* the mission's GPS records (the vehicles' +0x18 flags) */
static bool reticle_scanned;    /* 0x1014cad8: aiming at a contact opens the wider target list */

static int target_ok(const units *us, int pi, int i, int side)
{
    const unit *u = &us->u[i], *p = &us->u[pi];
    if (i == pi || u->cb.dead || !u->placed || u->mode == 10 || u->mode == 11) return 0;
    unsigned vf = tgt_msn && u->gps >= 0 && u->gps < tgt_msn->ngps ? tgt_msn->gps[u->gps].vflags : 0x400;
    if (side >= 0 && u->side != side) return 0;
    if ((!reticle_scanned && !(vf & 0x1400)) || (vf & 0x800)) return 0;
    float dx = u->s.x - p->s.x, dy = u->s.y - p->s.y, dz = u->s.z - p->s.z, d = SDL_sqrtf(dx * dx + dy * dy + dz * dz);
    if (!(vf & 0x1000) && d > 175000.0f) return 0;
    int k = u->cb.gr.stealth - p->cb.gr.sensors;
    if (k > 4) k = 4;
    static const int seen[5] = {0, 750, 500, 300, 150};
    if (k >= 1 && d / 100.0f > (float)seen[k]) return 0;
    return 1;
}

/* the structures the cycling runs on into (0x100b0379): not destroyed (+0 & 4), with 0x1400 and not 0x800 (the GT's
 * +0x14), their object shown, the side filter by their team's side (0x10042b22), within 175000 unless 0x1000 */
static const structures *tgt_sts;
static const world *tgt_w;

static int target_ok_s(const units *us, int pi, int k, int side, float *distance)
{
    if (!tgt_sts || !tgt_msn || k < 0 || k >= tgt_sts->n || k >= tgt_msn->ntgt) return 0;
    const mission_target *g = &tgt_msn->tgt[k];
    if (tgt_sts->s[k].dead || (g->gflags & 0x804) || (!reticle_scanned && !(g->gflags & 0x1400))) return 0;
    float centre[3];
    if (world_object_sphere(tgt_w, tgt_sts->s[k].inst, centre) < 0) return 0;
    int sd = g->team < 0 || g->team >= 64 ? 2 : tgt_msn->team_side[g->team];
    if (side >= 0 && sd != side) return 0;
    const unit *p = &us->u[pi];
    float dx = centre[0] - p->s.x, dy = centre[1] - p->s.y, dz = centre[2] - p->s.z;
    float d = SDL_sqrtf(dx * dx + dy * dy + dz * dz);
    if (distance) *distance = d;
    return (g->gflags & 0x1000) || d <= 175000.0f;
}

/* The cycling (0x100af750) walks the vehicle and structure tables, wrapping around the current target. */
static int next_target(const units *us, int pi, int cur, int dir, int side)
{
    int nv = us->n, ns = tgt_sts ? tgt_sts->n : 0, n = nv + ns, i;
    int ci = cur >= STRUCT_ID ? nv + cur - STRUCT_ID : cur;
    if (ci < 0 || dir == 0) { i = 0; dir = 1; }
    else i = ci + dir;
    for (int k = 0; k < n; k++, i += dir) {
        i = (i % n + n) % n;
        if (i < nv ? target_ok(us, pi, i, side) : target_ok_s(us, pi, i - nv, side, NULL))
            return i < nv ? i : STRUCT_ID + i - nv;
    }
    return cur;
}

/* E: the nearest enemy (0x100b0f74): the enemy filter's run from the start, the least 3D distance (+0xd4) within
 * 175000; none: the target stays */
static int nearest_enemy(const units *us, int pi, int cur)
{
    int best = cur;
    float bd = 3.4e38f;
    for (int i = 0; i < us->n; i++) {
        if (!target_ok(us, pi, i, 1)) continue;
        const unit *u = &us->u[i], *p = &us->u[pi];
        float dx = u->s.x - p->s.x, dy = u->s.y - p->s.y, dz = u->s.z - p->s.z, d = SDL_sqrtf(dx * dx + dy * dy + dz * dz);
        if (d < bd) { bd = d; best = i; }
    }
    for (int i = 0; tgt_sts && i < tgt_sts->n; i++) {
        float d;
        if (target_ok_s(us, pi, i, 1, &d) && d < bd) { bd = d; best = STRUCT_ID + i; }
    }
    return bd > 175000.0f ? cur : best;
}

static int next_nav(const mission *m, int cur, int dir)
{
    int n = m->nnav;
    for (int k = 1; k <= n; k++) {
        int i = ((cur < 0 ? (dir > 0 ? -1 : 0) : cur) + dir * k + n * 4) % n;
        if (m->nav[i].group == 0 && m->nav[i].visit) return i;   /* the player's group's shown navs (0x100889c9) */
    }
    return -1;
}

static int next_route_nav(const objectives *obj, const mission *m, int cur)
{
    for (int i = cur + 1; i < m->nnav && i < 0x80; i++)
        if (m->nav[i].group == 0 && m->nav[i].visit && !(obj->nav_seen[i] & 1u)) return i;
    return -1;
}

/* a squad mate's reply (0x100173e1): line `line` of its voice set, the set from its record's voice (0x10017766,
 * src/squad.h); slot 4 and those past it have none. Line 0 alternates between the set's first two (not used by the
 * orders) */
static void mate_reply(radio *rd, int slot, int voice, int line)
{
    if (slot < 1 || slot > 4 || slot == 4 || line < 0 || line > 9) return;   /* 0x10017766 skips slot 4 */
    int set = squad_voice_set(voice);
    if (set < 0 || set >= 20) return;
    char nm[12];
    snprintf(nm, sizeof nm, "%s", gear_voice_set[set][line]);
    for (char *c = nm; *c; c++) *c = (char)tolower((unsigned char)*c);
    radio_say(rd, nm, NULL);
}

static float bearing(float fx, float fz, float tx, float tz, float heading)
{
    float b = SDL_atan2f(tx - fx, tz - fz) * 180.0f / 3.14159265f - heading;
    while (b > 180) b -= 360;
    while (b < -180) b += 360;
    return b;
}

/* HG_NET_AUTO (a test aid for two headless sessions): the player's gear turns toward the nearest other player's,
 * walks while it is far and fires its selected weapon when it is ahead and in reach */
static void net_auto(units *us, int pi, sim_gear *pg, float *throttle, float *turn, int *trig, combatant *pc,
                     int *tgt)
{
    if (!getenv("HG_NET_AUTO") || pi < 0 || pc->dead) return;
    int best = -1;
    float bd = 1e30f;
    for (int i = 0; i < us->n; i++) {
        const unit *u = &us->u[i];
        if (i == pi || !u->remote || u->gps >= 0 || u->cb.dead) continue;
        float dx = u->s.x - pg->x, dz = u->s.z - pg->z, d = SDL_sqrtf(dx * dx + dz * dz);
        if (d < bd) { bd = d; best = i; }
    }
    *trig = 0;
    *throttle = 0;
    *turn = 0;
    if (best < 0) return;
    *tgt = best;
    float want = SDL_atan2f(us->u[best].s.x - pg->x, us->u[best].s.z - pg->z) * 180.0f / 3.14159265f;
    float e = want - sim_gear_view_yaw(pg);
    while (e > 180) e -= 360;
    while (e < -180) e += 360;
    pg->heading += e;   /* faced at once (a test aid, not the sim's turn) */
    e = 0;
    *throttle = 0;
    if (pc->sel < 0 || pc->sel >= pc->gr.nweapons || pc->state[pc->sel] < 0) combat_cycle(pc);
    *trig = SDL_fabsf(e) < 10 && bd < 9000 ? (SDL_GetTicks() / 300) & 1 : 0;
}

enum { SIM_WIDTH = 640, SIM_HEIGHT = 480 };
enum { MISSION_ERROR = -2, MISSION_EXIT = -1 };

typedef struct {
    raster_target scene;
    raster_gpu *gpu;
    raster_gpu_view gpu_view;
    SDL_Texture *texture, *hud_texture;
    uint32_t *resolved, *hud_pixels;
    int width, height;
    int scene_w, scene_h;
    int hud_width;   /* viewport width in the HUD's 480-line coordinates */
    hud_tiles dirty_hud;
} sim_frame;

typedef struct {
    raster_target scene;
    raster_gpu_view view;
    SDL_Texture *texture;
    uint32_t *resolved;
    int width, height;
    camera cam;
} sim_mfd;

static void sim_frame_free(sim_frame *frame)
{
    if (frame->gpu) raster_gpu_free_view(frame->gpu, &frame->gpu_view);
    else if (frame->texture) SDL_DestroyTexture(frame->texture);
    if (frame->hud_texture) SDL_DestroyTexture(frame->hud_texture);
    raster_free(&frame->scene);
    free(frame->resolved);
    free(frame->hud_pixels);
}

static int sim_frame_update(sim_frame *frame, SDL_Renderer *ren, unsigned display, int adaptive_height)
{
    int width, height, hud_width, pw = 0, ph = 0;
    if ((!SDL_GetRenderOutputSize(ren, &pw, &ph) || pw <= 0 || ph <= 0) && frame->width) {
        pw = frame->width;
        ph = frame->height;
    }
    int max_texture = (int)SDL_GetNumberProperty(SDL_GetRendererProperties(ren),
                                                SDL_PROP_RENDERER_MAX_TEXTURE_SIZE_NUMBER, 0);
    display_render_size(display, pw, ph, max_texture, &width, &height, &hud_width);
    int percent = display_scene_scale(display);
    int scale = display & DISPLAY_AA4 ? 2 : 1;
    int scene_h = percent ? SDL_max(1, height * percent / 100) : height;
    if (!percent && height >= 1080) scene_h = SDL_min(height, adaptive_height);
    if (frame->gpu && max_texture > 0 && scale > 1)
        scene_h = SDL_clamp(scene_h, 1, SDL_max(1, (int)((int64_t)(max_texture / scale) * height / width)));
    int scene_w = SDL_max(1, (int)(((int64_t)width * scene_h + height / 2) / height));
    if (width == frame->width && height == frame->height && scene_w == frame->scene_w &&
        scene_h == frame->scene_h && hud_width == frame->hud_width && scale == frame->scene.sample_scale) return 0;

    sim_frame next = {.width = width, .height = height, .hud_width = hud_width, .scene_w = scene_w, .scene_h = scene_h,
                      .gpu = frame->gpu};
    if (next.gpu) {
        if (!raster_gpu_make_view(next.gpu, &next.gpu_view, &next.scene, scene_w * scale, scene_h * scale)) goto failed;
        next.texture = next.gpu_view.texture;
    } else if (raster_init(&next.scene, scene_w * scale, scene_h * scale)) {
        SDL_OutOfMemory();
        return -1;
    }
    next.scene.sample_scale = scale;
    if (!next.gpu && scale == 2) {
        next.resolved = malloc((size_t)scene_w * scene_h * sizeof *next.resolved);
        if (!next.resolved) { SDL_OutOfMemory(); goto failed; }
    }
    if (!next.gpu)
        next.texture = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, scene_w, scene_h);
    if (!next.texture || !SDL_SetTextureBlendMode(next.texture, SDL_BLENDMODE_NONE) ||
        !SDL_SetTextureScaleMode(next.texture, scene_h == height ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_LINEAR))
        goto failed;
    bool output_changed = width != frame->width || height != frame->height;
    if (output_changed) {
        next.hud_pixels = calloc((size_t)width * height, sizeof *next.hud_pixels);
        if (!next.hud_pixels) { SDL_OutOfMemory(); goto failed; }
        next.hud_texture = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                                             width, height);
        if (!next.hud_texture || !SDL_SetTextureBlendMode(next.hud_texture, SDL_BLENDMODE_BLEND) ||
            !SDL_SetTextureScaleMode(next.hud_texture, SDL_SCALEMODE_NEAREST)) goto failed;
    }
    if (output_changed && !SDL_SetRenderLogicalPresentation(ren, width, height, SDL_LOGICAL_PRESENTATION_LETTERBOX))
        goto failed;
    if (!output_changed) {
        next.hud_pixels = frame->hud_pixels;
        next.hud_texture = frame->hud_texture;
        next.dirty_hud = frame->dirty_hud;
        frame->hud_pixels = NULL;
        frame->hud_texture = NULL;
    }

    sim_frame_free(frame);
    *frame = next;
    if (output_changed) display_confine_pointer(SDL_GetRenderWindow(ren));
    return 0;

failed:
    sim_frame_free(&next);
    return -1;
}

static void sim_frame_shot(SDL_Renderer *ren, const sim_frame *frame, SDL_Texture *scene_texture, uint32_t *scene,
                           bool hud_visible, SDL_Texture *inset_texture, const sim_mfd *inset,
                           SDL_FRect mfd_rect, const char *path)
{
    SDL_Surface *out = SDL_CreateSurface(frame->width, frame->height, SDL_PIXELFORMAT_ARGB8888);
    SDL_Surface *view = frame->gpu ? raster_gpu_read(ren, scene_texture) :
                        SDL_CreateSurfaceFrom(frame->scene_w, frame->scene_h, SDL_PIXELFORMAT_ARGB8888,
                                              scene, frame->scene_w * 4);
    if (out && view) {
        SDL_SetSurfaceBlendMode(view, SDL_BLENDMODE_NONE);
        SDL_ScaleMode scale = SDL_SCALEMODE_LINEAR;
        SDL_GetTextureScaleMode(scene_texture, &scale);
        if (frame->gpu) {
            Uint8 r, g, b;
            if (SDL_GetTextureColorMod(scene_texture, &r, &g, &b)) SDL_SetSurfaceColorMod(view, r, g, b);
        }
        SDL_BlitSurfaceScaled(view, NULL, out, NULL, scale);
        if (mfd_rect.w > 0) {
            SDL_Surface *camera = frame->gpu ? raster_gpu_read(ren, inset_texture) :
                SDL_CreateSurfaceFrom(inset->width, inset->height, SDL_PIXELFORMAT_ARGB8888,
                                      inset->resolved ? inset->resolved : inset->scene.color, inset->width * 4);
            if (camera) {
                SDL_Rect area = {(int)mfd_rect.x, (int)mfd_rect.y, (int)mfd_rect.w, (int)mfd_rect.h};
                SDL_SetSurfaceBlendMode(camera, SDL_BLENDMODE_NONE);
                SDL_BlitSurfaceScaled(camera, NULL, out, &area, SDL_SCALEMODE_LINEAR);
                SDL_DestroySurface(camera);
            }
        }
        if (hud_visible) {
            SDL_Surface *overlay = SDL_CreateSurfaceFrom(frame->width, frame->height, SDL_PIXELFORMAT_ARGB8888,
                                                         frame->hud_pixels, frame->width * 4);
            if (overlay) {
                SDL_SetSurfaceBlendMode(overlay, SDL_BLENDMODE_BLEND);
                SDL_BlitSurfaceScaled(overlay, NULL, out, NULL, SDL_SCALEMODE_NEAREST);
                SDL_DestroySurface(overlay);
            }
        }
        write_ppm(path, out->pixels, frame->width, frame->height);
    }
    SDL_DestroySurface(view);
    SDL_DestroySurface(out);
}

static void sim_gamma(uint32_t *pixels, size_t count, const unsigned char *lut)
{
    for (size_t i = 0; i < count; i++) {
        uint32_t c = pixels[i];
        pixels[i] = (c & 0xff000000u) | (uint32_t)lut[c >> 16 & 255] << 16 |
                    (uint32_t)lut[c >> 8 & 255] << 8 | lut[c & 255];
    }
}

static bool sim_hud_tiled(const sim_frame *frame)
{
    return frame->width <= HUD_TILE_COUNT * HUD_TILE_SIZE && frame->height <= HUD_TILE_COUNT * HUD_TILE_SIZE;
}

/* Coalesce runs of occupied tiles, clipping the last tile to the real framebuffer. */
static bool sim_hud_rect(hud_tiles *tiles, int width, int height, SDL_Rect *rect)
{
    for (int top = 0; top < HUD_TILE_COUNT; top++) {
        uint64_t row = tiles->rows[top];
        if (!row) continue;
        int left = 0;
        while (!(row & (UINT64_C(1) << left))) left++;
        int right = left + 1;
        while (right < HUD_TILE_COUNT && (row & (UINT64_C(1) << right))) right++;
        uint64_t mask = (UINT64_MAX << left) & (UINT64_MAX >> (HUD_TILE_COUNT - right));
        int bottom = top;
        do tiles->rows[bottom++] &= ~mask;
        while (bottom < HUD_TILE_COUNT && (tiles->rows[bottom] & mask) == mask);
        int x = left * HUD_TILE_SIZE, y = top * HUD_TILE_SIZE;
        *rect = (SDL_Rect){x, y, SDL_min(width, right * HUD_TILE_SIZE) - x,
                               SDL_min(height, bottom * HUD_TILE_SIZE) - y};
        return true;
    }
    return false;
}

static void sim_hud_clear(sim_frame *frame)
{
    if (!sim_hud_tiled(frame)) {
        memset(frame->hud_pixels, 0, (size_t)frame->width * frame->height * sizeof *frame->hud_pixels);
        return;
    }
    SDL_Rect rect;
    while (sim_hud_rect(&frame->dirty_hud, frame->width, frame->height, &rect))
        for (int y = rect.y; y < rect.y + rect.h; y++)
            memset(frame->hud_pixels + (size_t)y * frame->width + rect.x, 0, (size_t)rect.w * sizeof *frame->hud_pixels);
}

static bool sim_hud_draw(SDL_Renderer *ren, const sim_frame *frame, const uint8_t *gamma)
{
    hud_tiles tiles = frame->dirty_hud;
    bool tiled = sim_hud_tiled(frame);
    SDL_Rect rect = {0, 0, frame->width, frame->height};
    while (!tiled || sim_hud_rect(&tiles, frame->width, frame->height, &rect)) {
        uint32_t *src = frame->hud_pixels + (size_t)rect.y * frame->width + rect.x;
        if (gamma)
            for (int y = 0; y < rect.h; y++) sim_gamma(src + (size_t)y * frame->width, rect.w, gamma);
        if (!SDL_UpdateTexture(frame->hud_texture, &rect, src, frame->width * 4)) return false;
        if (!tiled) return SDL_RenderTexture(ren, frame->hud_texture, NULL, NULL);
    }
    tiles = frame->dirty_hud;
    while (sim_hud_rect(&tiles, frame->width, frame->height, &rect)) {
        SDL_FRect area = {(float)rect.x, (float)rect.y, (float)rect.w, (float)rect.h};
        if (!SDL_RenderTexture(ren, frame->hud_texture, &area, &area)) return false;
    }
    return true;
}

static void sim_mfd_free(sim_mfd *mfd, raster_gpu *gpu)
{
    if (gpu) raster_gpu_free_view(gpu, &mfd->view);
    else if (mfd->texture) SDL_DestroyTexture(mfd->texture);
    raster_free(&mfd->scene);
    free(mfd->resolved);
    *mfd = (sim_mfd){0};
}

static bool sim_mfd_update(sim_mfd *mfd, SDL_Renderer *ren, raster_gpu *gpu, int width, int height, int scale)
{
    if (mfd->width == width && mfd->height == height && mfd->scene.sample_scale == scale) return true;
    sim_mfd next = {.width = width, .height = height};
    if (gpu) {
        if (!raster_gpu_make_view(gpu, &next.view, &next.scene, width * scale, height * scale)) return false;
        next.texture = next.view.texture;
    } else {
        if (raster_init(&next.scene, width * scale, height * scale)) return false;
        next.texture = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, width, height);
        if (scale > 1) next.resolved = malloc((size_t)width * height * sizeof *next.resolved);
        if (!next.texture || (scale > 1 && !next.resolved)) goto failed;
    }
    if (!SDL_SetTextureBlendMode(next.texture, SDL_BLENDMODE_NONE) ||
        !SDL_SetTextureScaleMode(next.texture, SDL_SCALEMODE_NEAREST)) goto failed;
    next.scene.sample_scale = scale;
    sim_mfd_free(mfd, gpu);
    *mfd = next;
    return true;

failed:
    sim_mfd_free(&next, gpu);
    return false;
}

static void draw_vehicle_shadows(world *w, raster_target *target, const camera *cam, const units *vehicles,
                                 bool hide_player)
{
    for (int i = 0; i < vehicles->n; i++) {
        const unit *u = &vehicles->u[i];
        if (!u->placed || (u->player && hide_player)) continue;
        world_draw_vehicle_shadow(w, target, cam, u->s.x, u->s.z, u->gm.vclass, u->obj, u->gm.nparts);
    }
}

static bool draw_mfd_camera(sim_mfd *mfd, SDL_Renderer *ren, raster_gpu *gpu, SDL_FRect rect, int scale, world *w,
                            const units *vehicles, int player_index, const sim_gear *gear, bool shadows,
                            const float eye[3], int mode,
                            const combat_shot *missile, int cockpit, float near_z)
{
    const unit *player = &vehicles->u[player_index];
    camera cam = {.x = eye[0], .y = eye[1], .z = eye[2], .yaw = sim_gear_view_yaw(gear), .fov = 90.0f};
    switch (mode) {
    case MFD_REAR: cam.yaw = gear->heading + 180.0f; break;
    case MFD_COCKPIT: cam.pitch = -(gear->pitch.cur + gear->tilt.cur / 2.0f); break;
    case MFD_DOWN: cam.yaw = gear->heading; cam.pitch = -90.0f; break;
    case MFD_ORDNANCE:
        if (!missile) return false;
        views_ordinance((float[3]){missile->x, missile->y, missile->z},
                        (float[3]){missile->vx, missile->vy, missile->vz}, &cam);
        break;
    default: return false;
    }
    if (!sim_mfd_update(mfd, ren, gpu, (int)rect.w, (int)rect.h, scale)) return false;
    mfd->cam = cam;
    views_player_parts(w, player, mode == MFD_COCKPIT, 1);
    world_set_near(w, 8.0f);
    if (gpu) raster_gpu_begin(gpu);
    world_draw(w, &mfd->scene, &cam);
    if (shadows) draw_vehicle_shadows(w, &mfd->scene, &cam, vehicles, true);
    world_set_near(w, near_z);
    views_player_parts(w, player, 1, cockpit);
    if (gpu) return raster_gpu_end(gpu, &mfd->view, &mfd->scene);
    if (mfd->resolved) raster_resolve_4x(&mfd->scene, mfd->resolved);
    return true;
}

/* 0x10055e60 / 0x100562c5: scale the box with the projection's depth. The
 * original minimum is round(0x51f / 65536 * (height - 1)), 10 at 480 lines. */
static void target_bracket(hud_state *hs, const camera *cam, int width, const float point[3], float radius)
{
    float depth;
    hs->tgt_in_view = world_project_depth(cam, width, SIM_HEIGHT, point[0], point[1], point[2],
                                          &hs->tgt_x, &hs->tgt_y, &depth);
    if (hs->tgt_in_view) hs->tgt_size = SDL_max(10.0f, world_focal(cam, SIM_HEIGHT) * radius / depth);
}

/* LAUNCH_H has its own indexed VGA palette after the compressed shape. */
static Uint64 show_launch(SDL_Renderer *ren, hg_archive *a)
{
    size_t len;
    uint8_t *data = hga_load(a, "launch_h", "SHP", &len, NULL);
    hg_shape shape = {0};
    Uint64 shown = 0;
    if (!data || shp_parse(data, len, 0, &shape)) goto done;
    size_t off = rd_u32(data + 12);
    if (shape.w != SIM_WIDTH || shape.h != SIM_HEIGHT || off > len || len - off < 4) goto done;
    size_t count = rd_u32(data + off);
    if (!count || count > 256 || count > (len - off - 4) / 4) goto done;
    uint32_t pal[256] = {0};
    for (size_t i = 0; i < count; i++) {
        const uint8_t *p = data + off + 4 + i * 4;
        pal[p[0]] = 0xff000000u | (p[1] & 63u) << 18 | (p[2] & 63u) << 10 | (p[3] & 63u) << 2;
    }
    SDL_Surface *s = SDL_CreateSurface(shape.w, shape.h, SDL_PIXELFORMAT_ARGB8888);
    if (!s) goto done;
    for (int y = 0; y < shape.h; y++) {
        uint32_t *row = (uint32_t *)((uint8_t *)s->pixels + y * s->pitch);
        for (int x = 0; x < shape.w; x++) row[x] = pal[shape.px[y * shape.w + x]];
    }
    SDL_Texture *texture = SDL_CreateTextureFromSurface(ren, s);
    SDL_DestroySurface(s);
    if (texture) {
        SDL_RenderClear(ren);
        if (SDL_RenderTexture(ren, texture, NULL, NULL) && SDL_RenderPresent(ren)) shown = SDL_GetTicks();
        SDL_DestroyTexture(texture);
    }
done:
    shp_free(&shape);
    free(data);
    return shown;
}

static int run_mission(SDL_Renderer *ren, unsigned *display, hg_archive *a, const char *game, const char *scene,
                       const squad *sq, const char *player_gdf, unsigned abilities, const unsigned char *mp_gears,
                       int stock_rules)
{
    Uint64 launch = show_launch(ren, a);
    hg_keymap keys;
    keymap_load(&keys, game);
    hg_controller controller = {.profile = &keys.stick};
    SDL_Window *win = SDL_GetRenderWindow(ren);
    char err[256];
    int cooperative = stock_rules == NET_RULES_COOPERATIVE;
    int load_flags = cooperative ? MISSION_NETWORK_USERSTAR : netg && !stock_rules ? MISSION_LOCAL_BLOCKS : 0;
    world *w = world_load_mode(a, scene, load_flags, err, sizeof err);
    if (!w) { fprintf(stderr, "%s\n", err); return MISSION_ERROR; }
    /* the objectives; the player's GPS record would be USERSTAR's, flags 0x4006 (the shell's, 0x100ff1e6) */
    objectives obj;
    int mates = 0;   /* the wingmen the launch writes into USERSTAR (registered there as targets, 0x100ff1e6) */
    for (int i = 0; sq && i < 2; i++) if (sq->pilot[i] >= 0 && sq->gear[i][0]) mates |= 1 << i;
    unsigned player_mask = cooperative ? 0 : 0x4007;
    if (objectives_init(&obj, world_mission(w), -1, player_mask, mates)) {
        fprintf(stderr, "Could not allocate mission objectives.\n");
        world_free(w);
        return MISSION_ERROR;
    }
    sim_frame video = {0};
    if (!strcmp(SDL_GetRendererName(ren), "gpu")) {
        video.gpu = raster_gpu_create(ren);
        if (!video.gpu) {
            fprintf(stderr, "Could not initialize the mission GPU renderer: %s\n", SDL_GetError());
            objectives_free(&obj);
            world_free(w);
            return MISSION_ERROR;
        }
    }
    int adaptive_height = video.gpu ? 2880 : 720;
    double render_ms = 0;
    Uint64 adapt_at = 0;
    if (sim_frame_update(&video, ren, *display, adaptive_height)) {
        fprintf(stderr, "Could not create the mission framebuffer: %s\n", SDL_GetError());
        raster_gpu_destroy(video.gpu);
        objectives_free(&obj);
        world_free(w);
        return MISSION_ERROR;
    }
    raster_target *rt = &video.scene;
    options opts;
    options_load(&opts, game, netg != NULL);
    load_skygnd(w, game);
    static units us;
    const float internal_scale = netg ? MP_INTERNAL_SCALE : options_internal_scale(&opts);
    units_set_internal_scales(internal_scale, netg ? MP_INTERNAL_SCALE : 1.0f);
    const int reserved = netg ? net_round_players(netg, NULL) : 1 + (mates & 1) + ((mates >> 1) & 1);
    units_spawn(&us, w, a, reserved);
    if (netg && !(mpg = mp_open(netg, &us, w, a, us.n, mp_gears, stock_rules))) {
        fprintf(stderr, "Could not create the multiplayer vehicle table for %s\n", scene);
        sim_frame_free(&video);
        raster_gpu_destroy(video.gpu);
        objectives_free(&obj);
        world_free(w);
        return MISSION_ERROR;
    }
    /* the mission's CD track, looping (HGSIM 0x10015cdc / 0x10015e1a) */
    if (world_music(w) > 0 && audio_music_track(game, world_music(w)))
        fprintf(stderr, "music track %d not found (wavmap.ini, music/, or a CD image in the game folder)\n", world_music(w));
    static combat_shots shots;
    memset(&shots, 0, sizeof shots);
    static structures sts;
    tgt_sts = &sts; tgt_w = w;
    structures_init(&sts, w);
    /* the structures have their own test; the rest of the mission's objects stop shells by their polygons */
    for (int i = 0; i < sts.n; i++) { world_set_solid(w, sts.s[i].inst, 0); world_set_solid(w, sts.s[i].wreck, 0); }
    float aim_pt[3] = {0, 0, 0};
    battle bt = {.w = w, .us = &us, .st = &sts, .obj = &obj, .player_aim = aim_pt, .shots = &shots};
    us.scene_structures = &sts;
    us.mine_trigger = battle_trigger_mine;
    us.mine_ctx = &bt;
    units_aimd aimd;
    memset(&aimd, 0, sizeof aimd);
    fx_battle = &bt;
    {
        effects_ops fo = {w, fx_add, fx_set, fx_vehicle_pos, fx_ground, fx_radius, fx_turn, fx_splash, fx_vehicle_yaw};
        effects_init(&fx, &fo, (const char (*)[17])world_mission(w)->fx_model, world_mission(w)->fx_count);
        sts.fx = &fx;
    }
    combat_world cw = {&bt, battle_hit, battle_ground, battle_victim, battle_hit_other, battle_hit_vehicle,
                       battle_target_pos, battle_beam_ray, battle_ground_hit};
    hud_msg[0] = 0;
    static voices vo;
    vo.a = a;
    sfx_init(a);
    /* hgsnd.cfg's levels (HGSIM 0x100396ca at the sim's start; 0x100397ec writes it back at the end) */
    hg_sndcfg sc = opts.snd;
    audio_cfg_apply(&sc);
    sim_mfd inset = {0};
    int mission_error = 0, fled = 0, quit = 0, result = 0;
    bool paused = false, background = false, audio_paused = false, relative_mouse = false;
    bool cursor_hidden = false;
    int chat_to = -2;   /* -2 closed, -1 all players, otherwise a roster slot */
    char chat[MP_CHAT_INPUT + 1] = {0};
    size_t chat_length = 0;
    hud *hd = NULL;
    int brightness = sc.v[0x44 / 4];
    if (brightness < 0 || brightness > 15) brightness = 8;
    /* the escape screen's values (src/escmenu.h): as committed, and as being edited */
    escmenu_vals evc = {
        .bright = escmenu_value(brightness),
        .music = sc.v[SNDCFG_MUSIC], .fx = sc.v[SNDCFG_FX], .voice = sc.v[SNDCFG_VOICE],
        .particles = sc.v[0x28 / 4] != 0, .shadows = sc.v[0x30 / 4] != 0,
        .lights = sc.v[0x2c / 4] != 0,
        .joycenter = keys.autocenter < 0 ? sc.v[0x64 / 4] != 0 : keys.autocenter,
        .display = *display
    };
    escmenu_vals ev = evc;
    unsigned char gamma[2][256];
    int gamma_level = -1;
    shots.ev.ctx = &bt;
    shots.ev.fire = snd_fire;
    shots.ev.impact = snd_impact;
    shots.ev.killed = on_killed;
    shots.ev.spray = snd_spray;
    shots.ev.beam = beam_particles;
    shots.pool_ctx = w;
    shots.pool_cap = pool_cap;
    shots.pool_radius = pool_radius;
    shots.obj_flags = pool_obj_flags;
    {
        /* PartSpec.ini: the patched game folder's own (as SKYGND.PAR, load_skygnd), else the port's patch 1.2 copy,
         * else the game folder's */
        char pp[1200];
        const char *base = SDL_GetBasePath();
        int own = !fs_find_ci(game, "Patch", pp, sizeof pp);
        if (own && !fs_find_ci(game, "partspec.ini", pp, sizeof pp)) parts = particles_new(a, pp);
        else {
            snprintf(pp, sizeof pp, "%sgamedata/patch12/partspec.ini", base ? base : "");
            FILE *f = fopen(pp, "rb");
            if (!f && (f = fopen("gamedata/patch12/partspec.ini", "rb"))) snprintf(pp, sizeof pp, "gamedata/patch12/partspec.ini");
            if (f) { fclose(f); parts = particles_new(a, pp); }
            else parts = particles_new(a, !fs_find_ci(game, "partspec.ini", pp, sizeof pp) ? pp : NULL);
        }
    }
    if (parts) particles_set_sound(parts, laser_sound, NULL);
    memset(&mission_stats, 0, sizeof mission_stats);
    memset(&stat_result, 0, sizeof stat_result);
    stat_mates_lost = 0;
    memset(stat_slot_lost, 0, sizeof stat_slot_lost);
    static radio rd;
    audio_sfl_scan(game);   /* 0x1006a65c */
    radio_ops rops = {voice_start, voice_busy, voice_exists, &vo, voice_sfl, radio_voices_off, radio_show, radio_clock};
    sound_reg_reset();
    radio_init(&rd, &rops);
    ob_radio = &rd;
    static unsigned char was_dead[UNITS_MAX];
    memset(was_dead, 0, sizeof was_dead);
    obj_world ow = {.ctx = &bt, .vehicle_dead = ob_vehicle_dead, .structure_dead = ob_structure_dead,
                    .leader = ob_leader, .hit_by = ob_hit_by, .announce = ob_announce, .nav_reached = ob_nav_reached,
                    .vehicle_at = ob_vehicle_at, .structure_at = ob_structure_at, .contact_seen = ob_contact_seen};
    const int multiplayer_goals = mpg && mp_template_groups(mpg);
    const int objective_group = multiplayer_goals ? us.pgroup : 0;
    int has_mtbl = world_mission(w)->mtbl[objective_group].present, outcome = GROUP_RUNNING;
    long sim_ticks = 0, lost_at = 0;   /* lost_at: 0x10148e1c's tick once the gear is lost */
    int watched_unit = -1;
    bool spectating = false;
    g_sim_ticks = &sim_ticks;
    hud_msg_until = 0;
    camera cam;
    world_start_camera(w, &cam);
    /* the gear under the cockpit eye (0x100373fc): the eye object (+0x48, 0x100c4b81) on the standing skeleton, lifted
     * by its own offset's y (+0x524, 0x100c4c26): the Hunter's 155.6 + 15.73 = 171.3 above its root, 48.3 ahead, as
     * measured; the standing height is the soles' depth on that pose (+0x53c) */
    /* no gear from the shell (training, whose scenarios have no USERSTAR): the mission's own player record's */
    const char *pgdf = player_gdf && player_gdf[0] ? player_gdf : NULL;
    for (int k = 0; !pgdf && k < world_mission(w)->ngps; k++)
        if (world_mission(w)->gps[k].role == 0) pgdf = world_mission(w)->gps[k].gear;
    if (!pgdf) pgdf = "gdhuntea";
    const char *default_gdf = pgdf;
    if (mpg) {
        const char *selected = mp_stock_gear(mpg, mp_slot(mpg));
        if (selected) pgdf = selected;
    }
    float eye_up = 171.3f, eye_fwd = 48.3f, stand = 245.3f;
    const float rad = 3.14159265f / 180;
    {
        gearmodel pm;
        gear pgr;
        if (!gearmodel_load(a, pgdf, &pm) && !gear_load(a, pgdf, &pgr)) {
            int ty[GEAR_MAX_WEAPONS], ki[GEAR_MAX_WEAPONS];
            for (int q = 0; q < pgr.nweapons; q++) { ty[q] = pgr.weapon[q].type; ki[q] = pgr.weapon[q].kind; }
            gearmodel_stand(&pm, a, ty, ki, pgr.nweapons, pgr.version);
            if (pm.found_eye) { eye_up = pm.eye[1] + pm.eye_local[1]; eye_fwd = pm.eye[2]; }
            if (pm.stand > 0) stand = pm.stand;
        }
    }
    sim_gear pg;
    /* the start (world_start_camera puts the Hunter's eye there) */
    float gx = cam.x - 48.3f * SDL_sinf(cam.yaw * rad), gz = cam.z - 48.3f * SDL_cosf(cam.yaw * rad), gy = cam.y - 171.3f - 245.3f;
    if (mpg) {   /* the template's start nav, or the players side by side (the port's), on the ground there */
        mp_start_pos(mpg, mp_slot(mpg), &gx, &gz, &cam.yaw);
        int gf;
        float gh = world_ground_height(w, gx, gz, &gf);
        if (gf && mp_has_starts(mpg)) gy = gh;
    }
    cam.x = gx + eye_fwd * SDL_sinf(cam.yaw * rad); cam.z = gz + eye_fwd * SDL_cosf(cam.yaw * rad); cam.y = gy + stand + eye_up;
    sim_gear_init(&pg, gx, gy + stand, gz, cam.yaw, SIM_HUNTER_TOP_SPEED, stand);
    pg.player = 1;
    sim_control pctl;   /* the player's control block (0x101334d8), filled from INPUTW.MAP's keys */
    memset(&pctl, 0, sizeof pctl);
    player_sound psnd;
    memset(&psnd, 0, sizeof psnd);
    /* the player's gear (the game's, HGSHELL record +0x14 -> USERGEAR; the port's Hunter by default), on group 0's side */
    /* the internal points' multiplier: hgdif.cfg's difficulty (+5: x 12 / 6 / 1, 0x1004e4cc; set on B64) */
    pg.fall_damage = opts.dif[3] != 0;   /* the landing-damage option (hgdif +3, 0x1014a564 + 3) */
    particles_set_enabled(parts, opts.sel[OPT_PA]);
    world_set_options(w, opts.sel[OPT_OT], opts.sel[OPT_ST], opts.sel[OPT_TF]);
    world_set_dynamic_lights(w, opts.sel[OPT_ML]);   /* 0x10086a8e -> 0x1004b2c4 */
    int player_side = mpg && mp_template_groups(mpg) ? 0 : world_mission(w)->group_side[0];
    int pi = units_add_player(&us, w, a, pgdf, player_side, internal_scale, &pg);
    if (pi < 0) {
        fprintf(stderr, "Could not add player gear %s to %s\n", pgdf, scene);
        mission_error = 1;
        goto release_mission;
    }
    /* The shell's USERSTAR makes the campaign player the group leader. The port spawns that record here. */
    if (!mpg && us.lead[us.pgroup] == -1) us.lead[us.pgroup] = pi;
    if (mpg) {
        mp_set_local(mpg, pi);
        if (mp_add_remotes(mpg, default_gdf, &pg) != mp_count(mpg) - 1) {
            fprintf(stderr, "Could not load every multiplayer gear for %s\n", scene);
            mission_error = 1;
            goto release_mission;
        }
        if (multiplayer_goals) mp_bind_goals(mpg, &obj, &ow, &sts);
        if (getenv("HG_NET_FRAGILE"))   /* a test aid: the local gear at a tenth of its points */
            for (int z = 0; z < GEAR_ZONES; z++) { us.u[pi].cb.armor[z] *= 0.1f; us.u[pi].cb.internal[z] *= 0.1f; }
    }
    /* the wingmen (the launch's USERSTAR records, HGSHELL 0x100ff1e6): squad slots 1 and 2 */
    for (int i = 0; sq && i < 2; i++)
        if (sq->pilot[i] >= 0 && sq->gear[i][0] && units_add_mate(&us, w, a, sq->gear[i], i + 1, sq->voice[i]) < 0)
            fprintf(stderr, "wingman %d: gear %s not loaded\n", i + 1, sq->gear[i]);
    /* the design's top speed (0x1004e6a0: speed points x 47.1744; the Hunter's 7 give the MEASURED 330.22) */
    if (us.u[pi].cb.gr.speed_points > 0) pg.top_speed = us.u[pi].s.top_speed = us.u[pi].cb.gr.speed_points * 47.1744f;
    sim_gear_jets(&pg, us.u[pi].cb.gr.jump_jets, us.u[pi].cb.gr.torso_id);
    combatant *pcp = &us.u[pi].cb;
    /* Have a direct-fire weapon ready when the first loaded slot is a hand grenade. */
    if (pcp->sel < pcp->gr.nweapons && gear_weapon_kind(pcp->gr.weapon[pcp->sel].type) == 0x3d) {
        for (int k = 0; k < pcp->gr.nweapons; k++) {
            int kind = gear_weapon_kind(pcp->gr.weapon[k].type);
            if (pcp->state[k] < 0 || kind < 0 || kind >= 0x3d) continue;
            pcp->sel = k;
            break;
        }
    }
    if (abilities != (unsigned)-1) combat_set_pilot(pcp, abilities, internal_scale);
    if (pcp->gr.pilot & PILOT_BIT(PILOT_SKATER)) pg.skate_ticks = 90;   /* 0x1004f649 */
    us.impact_damage = pg.fall_damage;
    units_motion player_motion = {.vehicles = &us, .scene = w, .mover = pi};
    bool bumping = false;
    /* B64's Invulnerability / Unlimited Ammo (hgdif +1 / +0): the player's only (0x1005c1f8, 0x10059e9d, 0x100bb425) */
    pcp->invulnerable = options_invulnerable(&opts);
    pcp->unlimited_ammo = options_unlimited_ammo(&opts);
    mount_ctx mc = {&us.u[pi].gm, &pg};
    /* the HUD's set by the player gear's faction (0x10020d48(+0x613), 0x10053435): North H N.., South H S.. */
    player_faction = us.u[pi].gm.faction == 1;
    hd = hud_load(a, player_faction);
    gear g = pcp->gr;
    if (hd) hud_set_gear(hd, a, &g, 0);
    int sw = 0, show_hud = 1, free_cam = 0, trig_was = 0, started = 0, menu = 0, show_obj = 0;
    /* B64's Graphics Type (hgsnd +0x58): a software item starts the SOFTWARE look, a Direct3D device the 3D look;
     * without hgsnd.cfg the 3D look (the port's default). L still switches */
    if (options_graphics_3d(&opts) == 0) sw = world_set_software(w, 1);
    snd_player = pi;
    combat_seeker seeker = {0, 0, 0, 0};
    int tone_lock = 0, tone_acq = 0;
    long player_start = 0x43e + rand() % 0x16a;   /* 0x100620b8 state 1: 0x43e ticks and a random 0..0x169 */
    player_active = 0;
    pcp->report = player_report;
    pcp->report_ctx = &rd;
    if (mpg) mp_initial_gears(mpg, &pg);
    float throttle = 0, pitch = 0;
    bool autopilot = false;
    enum { VISION_NORMAL, VISION_IR, VISION_LOW_LIGHT } vision = VISION_NORMAL;
    int tick_ms = 0;
    int tgt = -1, nav = -1, frame = 0, stgt = -1, reticle_hit = -1;
    bool auto_target_seen = false;
    int last_target = -1;
    long acquired_at = 0;
    int td_on = 0;   /* the target display (0x10123d60, command 0x12: F9) */
    if (getenv("HG_TD")) { td_on = 1; tgt = atoi(getenv("HG_TD")); }   /* a test aid: the display on, that vehicle targeted */   /* stgt: a structure targeted (the cycling's 0x400 | k) */
    static views vw;
    views_init(&vw, 0);
    if (getenv("HG_VIEW")) vw.view = atoi(getenv("HG_VIEW")) == 1 ? VIEW_TRACK : VIEW_COCKPIT;   /* a test aid */
    int glance = 0;
    /* the analog controls (src/input.h: zoom_factor, pilot_tilt, the track view's) and the radar / HUD state
     * (src/radar.h); a reset asked by COCKPIT_VIEW (0x1003b3ba case 0x14: 0x1013355a / 0x1013355d / 0x10133570) */
    static hg_axis ax[AX_COUNT];
    hg_axes_init(ax);
    static radar rdr;
    radar_init(&rdr);
    radar_load_hud(&rdr, game);
    if (getenv("HG_MAP")) { rdr.req = 1; rdr.mode = 1; radar_map_key(&rdr, 1, 1, 0); }   /* a test aid: the map open */
    int ax_reset = 0;
    tgt_msn = world_mission(w);
    reticle_scanned = false;
    /* Keep the splash readable on fast disks without delaying network peers. */
    if (launch && !netg) {
        Uint64 elapsed = SDL_GetTicks() - launch;
        if (elapsed < 500) SDL_Delay((Uint32)(500 - elapsed));
    }
    Uint64 last = SDL_GetTicks(), start = last;
    SDL_Scancode resume_key = SDL_SCANCODE_UNKNOWN;
    bool fire_pressed = false;
    bool pickup_done = false;
    int group_pressed = 0;   /* 1 current group, 2..4 numbered groups */
    long end_at = 0, self_destruct_at = 0;
    bool self_destructed = false;
    /* Shot serials restart with the combat state at each launch. */
    particle_trail trails[COMBAT_MAX_SHOTS] = {{0}};
    int particle_phase = 0, particle_sample = 0;
    unsigned shot_model_serial[COMBAT_MAX_SHOTS] = {0};
    float shot_m[COMBAT_MAX_SHOTS][9];
    controller_open(&controller);
    bool input_focused = true;
    bool dragging_torso = false;
    float drag_pan = 0, drag_tilt = 0;
    bool can_capture_mouse = true, mouse_fire = false;
    unsigned feedback_until = 0;
    float last_stick_tilt = 0, last_stick_pan = 0;
    SDL_JoystickID last_stick = 0;
    for (int run = 1; run;) {
        bool was_paused = paused || background || (!mpg && menu < 0);
        int shots_before = mission_stats.shots, taken_before = mission_stats.taken;
        bool bumped_frame = false;
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (display_handle_event(win, &e)) continue;
            if (e.type == SDL_EVENT_QUIT) { run = 0; quit = 1; }
            /* WM_ACTIVATEAPP in the original (0x1007144e) uses the same single-player pause timer. */
            if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST || e.type == SDL_EVENT_WINDOW_MINIMIZED) {
                background = !mpg;
                input_focused = false;
                dragging_torso = false;
                fire_pressed = false;
                mouse_fire = false;
                group_pressed = 0;
                resume_key = SDL_SCANCODE_UNKNOWN;
                if (keys.rumble) controller_rumble(&controller, 0, 0, 0);
            } else if (e.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
                background = false;
                input_focused = true;
            }
            if (e.type == SDL_EVENT_KEY_UP && e.key.scancode == resume_key) resume_key = SDL_SCANCODE_UNKNOWN;
            bool key_down = e.type == SDL_EVENT_KEY_DOWN;
            SDL_Keycode kc = key_down ? e.key.key : controller_event(&controller, &e, menu != 0);
            if (chat_to >= -1) {
                if (!input_focused) continue;
                if (e.type == SDL_EVENT_TEXT_INPUT) {
                    const unsigned char *p = (const unsigned char *)e.text.text;
                    for (; *p && chat_length < MP_CHAT_INPUT; p++)
                        if (*p >= 32 && *p <= 126) chat[chat_length++] = (char)*p;
                    chat[chat_length] = 0;
                } else if (key_down && kc == SDLK_BACKSPACE) {
                    if (chat_length) chat[--chat_length] = 0;
                } else if (key_down && !e.key.repeat && (kc == SDLK_RETURN || kc == SDLK_KP_ENTER || kc == SDLK_ESCAPE)) {
                    if (kc != SDLK_ESCAPE && mp_chat(mpg, chat_to, chat))
                        display_message("Could not send chat", last);
                    chat_to = -2;
                    SDL_StopTextInput(win);
                    SDL_ResetKeyboard();
                    resume_key = e.key.scancode;
                }
                continue;
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_RIGHT && dragging_torso) {
                dragging_torso = false;
                /* Stop following the drag at the actual pose. Keep the simulation's
                 * torso lag for held input, keyboard, joystick and classic mouse. */
                if (!free_cam && !menu && !paused && !pg.feet) {
                    /* Include any final motion queued with button-up before the next simulation tick. */
                    pg.twist.cur = SDL_clamp(pg.twist.cur + drag_pan, -90.0f, 90.0f);
                    pg.tilt.cur = SDL_clamp(pg.tilt.cur + drag_tilt, -60.0f, 60.0f);
                    hg_axis_set(&ax[AX_TORSO_PAN], pg.twist.cur);
                    hg_axis_set(&ax[AX_TORSO_TILT], pg.tilt.cur);
                    pg.twist.target = pg.twist.cur;
                    pg.tilt.target = pg.tilt.cur;
                }
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT)
                mouse_fire = false;
            if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
                !menu && !paused && !background && input_focused && !free_cam && started == 2 && !pcp->dead) {
                if (e.button.button == SDL_BUTTON_LEFT) {
                    kc = SDLK_SPACE;
                    mouse_fire = true;
                } else if (e.button.button == SDL_BUTTON_RIGHT && keys.mouse_classic) kc = SDLK_RETURN;
            }
            if (key_down || kc != SDLK_UNKNOWN) {
                if (!input_focused) continue;
                SDL_Keymod mod = key_down ? e.key.mod : 0;
                SDL_Scancode scancode = key_down ? e.key.scancode : SDL_SCANCODE_UNKNOWN;
                bool repeat = key_down && e.key.repeat;
                bool ctrl = (mod & SDL_KMOD_CTRL) != 0;
                hg_action action = key_down ? keymap_pressed(&keys, scancode, mod) : keymap_gamepad(kc);
                bool hud_hotkey = scancode == SDL_SCANCODE_H && action == KEY_NONE &&
                                  !(mod & (SDL_KMOD_CTRL | SDL_KMOD_SHIFT | SDL_KMOD_ALT | SDL_KMOD_GUI));
                if (paused) {
                    if (!repeat && !(kc >= SDLK_LCTRL && kc <= SDLK_RGUI) && kc != SDLK_MODE) {
                        paused = false;
                        resume_key = scancode;
                        if (!key_down) controller.block_fire = true;
                    }
                    continue;
                }
                if (resume_key != SDL_SCANCODE_UNKNOWN && scancode == resume_key) continue;
                /* HGSIM's PAUSE_GAME (0x1003c7b2), with a fresh key press to leave it (0x10071831). */
                if (action == KEY_PAUSE) {
                    if (!mpg && menu >= 0 && !repeat) {
                        paused = true;
                        fire_pressed = false;
                    }
                    continue;
                }
                if (repeat) {
                    /* Menu navigation and continuous adjustments may repeat. Confirmations and toggles fire once. */
                    if (menu && kc != SDLK_LEFT && kc != SDLK_RIGHT && kc != SDLK_UP && kc != SDLK_DOWN) continue;
                    if (kc >= SDLK_0 && kc <= SDLK_9) continue;   /* a held radio choice must not set throttle after closing */
                    switch (action) {
                    case KEY_RADIO_MISSION: case KEY_RADIO_1: case KEY_RADIO_2: case KEY_RADIO_3:
                    case KEY_RADIO_4: case KEY_RADIO_5: case KEY_RADIO_6: case KEY_COCKPIT: case KEY_HUD:
                    case KEY_MAP: case KEY_RADAR_MODE: case KEY_TARGET_DISPLAY: case KEY_MISSILE:
                    case KEY_MFD_MAIN: case KEY_MFD_TARGET: case KEY_MFD_SPEED: case KEY_MFD_AUX22:
                    case KEY_MFD_AUX27: case KEY_MFD_AUX28: case KEY_MFD_AUX29: case KEY_HUD_DEFAULT:
                    case KEY_HUD_SAVE: case KEY_HUD_COMPASS:
                    case KEY_OBJECTIVES: case KEY_REVERSE: case KEY_CYCLE_WEAPON:
                    case KEY_THROTTLE_0: case KEY_THROTTLE_1: case KEY_THROTTLE_2: case KEY_THROTTLE_3:
                    case KEY_THROTTLE_4: case KEY_THROTTLE_5: case KEY_THROTTLE_6: case KEY_THROTTLE_7:
                    case KEY_THROTTLE_8: case KEY_THROTTLE_9:
                        continue;
                    default: break;
                    }
                    if (kc == SDLK_ESCAPE || hud_hotkey || kc == SDLK_GRAVE || (kc == SDLK_F12 && ctrl)) continue;
                }
                if (spectating && !end_at && !menu && key_down && !repeat) {
                    if (scancode == SDL_SCANCODE_SPACE && !ctrl) {
                        if (mp_can_regenerate(mpg)) {
                            if (mp_request_regeneration(mpg)) resume_key = scancode;
                        } else {
                            watched_unit = mp_next_spectator_target(mpg, watched_unit);
                            vw.was = -1;
                        }
                        continue;
                    }
                    if (scancode == SDL_SCANCODE_Q && ctrl) { run = 0; result = 0; continue; }
                }
                /* the radio menus (GAMEKEY.MAP: F1 MISSION_CHANNEL_MENU, F2..F7 SQUADMATE1..6_CHANNEL_MENU): a key opens
                 * its menu (AFXHDMSB) or closes it; F2.. with no such squad mate beeps (AFXHDWPS). While a menu is open
                 * the digits pick its items and Esc closes it (0x10063231: keys '0'..'9', Esc 0x1b) */
                if (action >= KEY_RADIO_MISSION && action <= KEY_RADIO_6) {
                    if (menu < 0) continue;
                    if (mpg) {
                        int slot = action == KEY_RADIO_MISSION ? -1 : (int)action - KEY_RADIO_1;
                        if (slot >= mp_slot(mpg) && slot >= 0) slot++;
                        if (slot < mp_count(mpg) && SDL_StartTextInput(win)) {
                            chat_to = slot;
                            chat_length = 0;
                            chat[0] = 0;
                            menu = 0;
                            if (keys.rumble) controller_rumble(&controller, 0, 0, 0);
                            sfx_flat("AFXHDMSB", 0, 0, 0x32);
                        } else sfx_flat("AFXHDWPS", 0, 0, 0x32);
                        continue;
                    }
                    int want = 1 + (action - KEY_RADIO_MISSION);
                    if (menu == want) menu = 0;
                    else if (want == 1 || units_squad_mate(&us, pi, want - 1) >= 0) { menu = want; sfx_flat("AFXHDMSB", 0, 0, 0x32); }
                    else sfx_flat("AFXHDWPS", 0, 0, 0x32);
                    continue;
                }
                if (menu && kc == SDLK_ESCAPE) {
                    if (menu <= ESCMENU_BRIGHT) {   /* a submenu left (list state 5: the cancels): back as committed */
                        ev = evc;
                        audio_set_levels(evc.fx, evc.voice, evc.music);
                    }
                    menu = 0;
                    continue;
                }
                /* MAIN_MENU Esc (command 0x4b -> 0x10062aba(5)): the sim's main menu (src/escmenu.h) */
                if (!menu && kc == SDLK_ESCAPE) {
                    menu = ESCMENU_MAIN;
                    fire_pressed = false;
                    sfx_flat("AFXHDMSB", 0, 0, 0x32);
                    continue;
                }
                if (menu < 0) {
                    int act = ESCMENU_NONE;
                    if (kc >= SDLK_0 && kc <= SDLK_9) act = escmenu_pick(menu, (int)(kc - SDLK_0), &ev);
                    else if (kc == SDLK_UP || kc == SDLK_DOWN) {
                        int previous = ev.sel;
                        escmenu_move(menu, kc == SDLK_UP ? -1 : 1, &ev);
                        if (ev.sel != previous) sfx_flat("AFXHDWPS", 0, 0, 0x32);
                        continue;
                    } else if (kc == SDLK_LEFT || kc == SDLK_RIGHT) act = escmenu_adjust(menu, kc == SDLK_LEFT ? -1 : 1, &ev);
                    else if ((kc == SDLK_RETURN || kc == SDLK_KP_ENTER) && !repeat && !(mod & SDL_KMOD_ALT))
                        act = escmenu_activate(menu, &ev);
                    if (act == ESCMENU_NONE || act == ESCMENU_UNSUPPORTED) continue;
                    sfx_flat("AFXHDWPS", 0, 0, 0x32);
                    if (act == ESCMENU_STEP) {
                        /* Brightness is previewed when the frame is presented. Audio updates immediately. */
                        if (menu == ESCMENU_AUDIO) audio_set_levels(ev.fx, ev.voice, ev.music);
                        continue;
                    }
                    if (act == ESCMENU_COMMIT && menu == ESCMENU_DISPLAY) {
                        if (sim_frame_update(&video, ren, ev.display, adaptive_height)) {
                            fprintf(stderr, "Could not apply display settings: %s\n", SDL_GetError());
                            display_message("Could not apply display settings", last);
                            continue;
                        }
                        if (((ev.display ^ *display) & DISPLAY_VSYNC) &&
                            !SDL_SetRenderVSync(ren, (ev.display & DISPLAY_VSYNC) != 0)) {
                            fprintf(stderr, "Could not change VSync: %s\n", SDL_GetError());
                            ev.display ^= DISPLAY_VSYNC;
                            display_message("VSync change unavailable", last);
                        }
                        if (display_save(game, ev.display, ev.display ^ *display)) {
                            fprintf(stderr, "Could not save hgport.cfg in %s\n", game);
                            display_message("Display settings could not be saved", last);
                        }
                        *display = ev.display;
                        ev.sel = 0;
                        evc = ev;
                        menu = ESCMENU_MAIN;
                        continue;
                    }
                    if (act == ESCMENU_COMMIT) {
                        /* Accept (list state 4): the setters - hgsnd v[1..3] (0x1001569c), +0x44 (0x10018650), +0x28
                         * (0x10086a56: the particles), +0x30, +0x2c, +0x64 - and back to the main list */
                        if (menu == ESCMENU_BRIGHT) sc.v[0x44 / 4] = escmenu_level(ev.bright);
                        if (menu == ESCMENU_AUDIO) {
                            sc.v[SNDCFG_MUSIC] = ev.music; sc.v[SNDCFG_FX] = ev.fx; sc.v[SNDCFG_VOICE] = ev.voice;
                            audio_set_levels(ev.fx, ev.voice, ev.music);
                        }
                        if (menu == ESCMENU_COMBAT) {
                            sc.v[0x28 / 4] = ev.particles; sc.v[0x30 / 4] = ev.shadows;
                            sc.v[0x2c / 4] = ev.lights;
                            if (keys.autocenter < 0) sc.v[0x64 / 4] = ev.joycenter;
                            if (parts) particles_set_enabled(parts, ev.particles);
                            world_set_dynamic_lights(w, ev.lights);
                        }
                        ev.sel = 0;
                        evc = ev;
                        menu = ESCMENU_MAIN;
                        continue;
                    }
                    ev.sel = 0;
                    if (act == ESCMENU_OPEN_ABORT) menu = ESCMENU_ABORT;
                    else if (act == ESCMENU_OPEN_FLEE) menu = ESCMENU_FLEE;
                    else if (act == ESCMENU_OPEN_BRIGHT) menu = ESCMENU_BRIGHT;
                    else if (act == ESCMENU_OPEN_AUDIO) menu = ESCMENU_AUDIO;
                    else if (act == ESCMENU_OPEN_COMBAT) menu = ESCMENU_COMBAT;
                    else if (act == ESCMENU_OPEN_DISPLAY) menu = ESCMENU_DISPLAY;
                    else menu = 0;
                    if (act == ESCMENU_DO_ABORT) { pcp->invulnerable = 0; run = 0; result = 0; }
                    if (act == ESCMENU_DO_FLEE && pi >= 0 && !pcp->dead) {
                        /* 0x100308a8: 0x10131458 = 1 - the end at once (0x1003ad72's other path, 0x16a ticks), and
                         * SimMain returns 0xff, on which HG.EXE leaves (0x402710: (char)result == -1) */
                        fled = 1;
                        if (!end_at) end_at = sim_ticks + 0x16a;
                        pcp->invulnerable = 0;
                        pcp->dead = 1;
                        on_killed(&bt, pi, pi);
                    }
                    continue;
                }
                if (menu && kc >= SDLK_0 && kc <= SDLK_9) {
                    int item = (int)(kc - SDLK_1);
                    if (item < 0) {
                        if (menu > 1) menu = 0;   /* 0 selects the squad menu's exit entry */
                        continue;
                    }
                    if (item >= (menu == 1 ? 3 : 6)) continue;
                    if (menu == 1) {
                        int k = objectives_radio_slot(&obj, objective_group, item);
                        if (k >= 0) objectives_call(&obj, objective_group, k);   /* 0x10009d0e: the objective becomes a 0x10000 */
                    } else {
                        int m = units_squad_mate(&us, pi, menu - 1);
                        if (m >= 0) {
                            static const int orders[] = {UNIT_ORDER_ATTACK, UNIT_ORDER_FLANK, UNIT_ORDER_DEFEND,
                                                         UNIT_ORDER_SCOUT, UNIT_ORDER_COVER, UNIT_ORDER_FORM};
                            int target = stgt >= 0 ? STRUCT_ID + stgt : tgt;
                            int line = units_squad_order(&us, w, m, orders[item], target, nav);
                            mate_reply(&rd, menu - 1, us.u[m].voice, line);
                        }
                    }
                    sfx_flat("AFXHDWPS", 0, 0, 0x32);
                    menu = 0;
                    continue;
                }
                /* DISPLAY_OBJECTIVES cycles through a score list in multiplayer (0x1003c5d4). */
                if (action == KEY_OBJECTIVES) {
                    if (!repeat && show_hud && rdr.hud) show_obj = (show_obj + 1) % (mpg ? 3 : 2);
                    continue;
                }
                if (kc == SDLK_F12 && ctrl) { run = 0; result = 1; }
                if (kc == SDLK_L && ctrl && !repeat) sw = world_set_software(w, !sw);
                if ((action == KEY_INFRARED || action == KEY_LOW_LIGHT) && !repeat && !free_cam && started == 2 && !pcp->dead) {
                    int infrared = action == KEY_INFRARED;
                    if (!(pcp->gr.head_flags & (infrared ? 1u : 2u)))
                        display_message(infrared ? "INFRARED NOT FUNCTIONING" : "LOW-LIGHT NOT FUNCTIONING", last);
                    else if ((infrared && vision == VISION_IR) || (!infrared && vision == VISION_LOW_LIGHT))
                        vision = VISION_NORMAL;
                    else {
                        vision = infrared ? VISION_IR : VISION_LOW_LIGHT;
                        player_report(&rd, infrared ? 0 : 1, 1);
                    }
                }
                if (hud_hotkey) show_hud = !show_hud;
                if (kc == SDLK_GRAVE && ctrl) free_cam = !free_cam;   /* the port's free camera */
                if (!menu && !free_cam && action == KEY_FIRE && !repeat) fire_pressed = true;
                if (!menu && !free_cam && !repeat && started == 2 && !pcp->dead && !self_destruct_at) {
                    /* INPUTW.MAP: assign the current slot, fire one group, or toggle Space between the two modes. */
                    if (action >= KEY_ASSIGN_GROUP_1 && action <= KEY_ASSIGN_GROUP_3) {
                        if (pcp->sel >= 0 && pcp->sel < pcp->gr.nweapons) pcp->wgroup[pcp->sel] = action - KEY_ASSIGN_GROUP_1;
                        continue;
                    }
                    if (action == KEY_GROUP_MODE) {
                        pcp->fire_all = !pcp->fire_all;
                        player_report(&rd, 33, pcp->fire_all);
                    }
                    if (action >= KEY_FIRE_GROUP && action <= KEY_FIRE_GROUP_3)
                        group_pressed = 1 + (action - KEY_FIRE_GROUP);
                    if (action == KEY_SELF_DESTRUCT) {
                        /* 0x1006061b enters state 7. 0x10061db5 destroys the gear once its timer expires. */
                        self_destruct_at = sim_ticks + 0x16a;
                        continue;
                    }
                }
                /* INPUTW.MAP: skate *W, standup *S, crouch Tab, jumpjet_enabled J, reverse_direction *Backspace /
                 * *BackQuote, feet_to_torso *M, torso_pan_reset / torso_tilt_reset Keypad5 */
                if (action == KEY_SKATE) pctl.skate = 1;
                if (action == KEY_JUMP) pctl.jump = 1;
                if (action == KEY_REVERSE) pctl.reverse = 1;
                if (action == KEY_FEET_TO_TORSO) pctl.feet_to_torso = 1;
                if (action == KEY_CENTER_TORSO || action == KEY_CENTER_PAN) hg_axis_set(&ax[AX_TORSO_PAN], 0);
                if (action == KEY_CENTER_TORSO) hg_axis_set(&ax[AX_TORSO_TILT], 0);
                if (!free_cam && action >= KEY_TARGET_NEXT && action <= KEY_ENEMY_NEAREST) {
                    int cur = stgt >= 0 ? STRUCT_ID + stgt : tgt;
                    int side = action >= KEY_ALLY_NEXT ? 0 : action >= KEY_ENEMY_NEXT ? 1 : -1;
                    int dir = (action == KEY_TARGET_PREV || action == KEY_ENEMY_PREV || action == KEY_ALLY_PREV) ? -1 : 1;
                    int v = action == KEY_ENEMY_NEAREST ? nearest_enemy(&us, pi, cur) : next_target(&us, pi, cur, dir, side);
                    stgt = v >= STRUCT_ID ? v - STRUCT_ID : -1;
                    tgt = v < STRUCT_ID ? v : -1;
                }
                /* COCKPIT_VIEW 'c' (command 0x14): the cockpit to the track view, anything else to the cockpit;
                 * ORDINANCE_VIEW F10 (0x25 -> 0x1001ca8a): the view on the player's last missile while it flies */
                if (action == KEY_COCKPIT && pi >= 0 && !us.u[pi].cb.dead) {
                    /* 0x1003b3ba case 0x14: the cockpit (the map closed) to the track view; else the map closes
                     * (0x100891fc), the cockpit, the pilot's tilt / pan and the zoom reset */
                    if (vw.view == VIEW_COCKPIT && rdr.mode != 4) vw.view = VIEW_TRACK;
                    else {
                        if (rdr.mode == 4) radar_map_key(&rdr, 1, 0, (int)sim_ticks);
                        vw.view = VIEW_COCKPIT;
                        ax_reset = 1;
                    }
                }
                /* TOGGLE_HUD F11 (case 0x2b; AFXHDWPS while the gear runs), RADAR_MAP_TOGGLE F8 (case 0x4a: the
                 * satellite uplink, the head's option bit 7, +0xbb3), RADAR_ZOOM_IN / OUT x / Shift+x (cases 0x47 /
                 * 0x48: hgdif.cfg +9 must be set) */
                if (action == KEY_HUD && radar_toggle_hud(&rdr) && started == 2) sfx_flat("AFXHDWPS", 0, 0, 0x32);
                /* TARGET_DISPLAY F9 (case 0x12): 0x10123d60 ^= 1, AFXHDWPS when the vehicle record's +0x18 has 0x2000 */
                if (action == KEY_TARGET_DISPLAY) {
                    td_on ^= 1;
                    if (pi >= 0 && (us.u[pi].vflags & 0x2000)) sfx_flat("AFXHDWPS", 0, 0, 0x32);
                }
                if (action == KEY_MAP) radar_map_key(&rdr, (pcp->gr.head_flags & 0x80) != 0, started == 2, (int)sim_ticks);
                if (action == KEY_RADAR_IN || action == KEY_RADAR_OUT) radar_zoom(&rdr, action == KEY_RADAR_IN ? 1 : 2, opts.dif[9]);
                if (action == KEY_RADAR_RESET) radar_zoom(&rdr, 0, opts.dif[9]);
                if (action == KEY_RADAR_MODE) radar_next_mode(&rdr);
                if (action >= KEY_MFD_MAIN && action <= KEY_MFD_AUX29) {
                    radar_cycle_mfd(&rdr, action - KEY_MFD_MAIN);
                    if (pi >= 0 && (us.u[pi].vflags & 0x2000)) sfx_flat("AFXHDWPS", 0, 0, 0x32);
                }
                if (action == KEY_HUD_DEFAULT) radar_hud_defaults(&rdr);
                if (action == KEY_HUD_COMPASS) rdr.layout.compass ^= 1;
                if (action == KEY_HUD_SAVE)
                    display_message(radar_save_hud(&rdr, game) ? "Could not save HUD layout" : "HUD layout saved", last);
                if (action == KEY_MISSILE && !free_cam) views_open_missile(&vw, &shots);
                if (action == KEY_TARGET_RETICLE && !free_cam) {
                    /* Use the hit behind the displayed reticle, including scenery that can block it. */
                    reticle_scanned = true;   /* 0x100b0bd8 opens targeting to objects absent from the radar list */
                    if (reticle_hit >= 0 && reticle_hit < us.n && target_ok(&us, pi, reticle_hit, -1)) {
                        tgt = reticle_hit;
                        stgt = -1;
                    } else if (reticle_hit >= STRUCT_ID && reticle_hit < STATIC_ID &&
                               target_ok_s(&us, pi, reticle_hit - STRUCT_ID, -1, NULL)) {
                        stgt = reticle_hit - STRUCT_ID;
                        tgt = -1;
                    }
                }
                if (action == KEY_NAV_NEXT || action == KEY_NAV_PREV)
                    nav = next_nav(world_mission(w), nav, action == KEY_NAV_NEXT ? 1 : -1);
                if (action == KEY_AUTOPILOT && !free_cam && !repeat && started == 2 && !pcp->dead) {
                    if (!(pcp->gr.head_flags & 0x10)) {
                        sfx_flat("AFXHDWPS", 0, 0, 0x32);
                        display_message("AUTOPILOT NOT EQUIPPED", last);
                    } else if (autopilot) {
                        autopilot = false;
                        display_message("AUTOPILOT OFF", last);
                    } else {
                        if (nav < 0) nav = next_route_nav(&obj, world_mission(w), -1);
                        if (nav >= 0) {
                            autopilot = true;
                            display_message("AUTOPILOT ON", last);
                            us.u[pi].av_dir = us.u[pi].av_obj = us.u[pi].av_next = 0;
                            player_report(&rd, 2, 1);
                        } else display_message("AUTOPILOT: NO ROUTE", last);
                    }
                }
                /* weapon_cycle: Enter (KEYBOARD.MAP) */
                if (action == KEY_CYCLE_WEAPON) {
                    combat_cycle(pcp);
                    sfx_flat("AFXHDWPS", 0, 0, 0x32);   /* 0x100620b8 */
                }
                /* throttle keys: 1 = 0, 2..9 = 1/9 .. 8/9, 0 = full (MEASURED in the original: the control's
                 * throttle reads 4/9 x 1/64 after 5, 8/9 x 1/64 after 9, 1/64 after 0) */
                if (action >= KEY_THROTTLE_0 && action <= KEY_THROTTLE_9)
                    throttle = (float)(action - KEY_THROTTLE_0) / 9.0f;
                /* throttle_plus / throttle_minus: Equal / Minus (a ninth a press: the port's step) */
                if (action == KEY_THROTTLE_UP) throttle = SDL_min(1.0f, throttle + 1.0f / 9.0f);
                if (action == KEY_THROTTLE_DOWN) throttle = SDL_max(0.0f, throttle - 1.0f / 9.0f);
            }
            if (!paused && !background && !menu && input_focused && e.type == SDL_EVENT_MOUSE_MOTION &&
                ((keys.mouse_classic && !free_cam) ||
                 (e.motion.state & (free_cam ? SDL_BUTTON_LMASK : SDL_BUTTON_RMASK)))) {
                if (free_cam) {
                    cam.yaw += e.motion.xrel * 0.25f;
                    pitch -= e.motion.yrel * 0.25f;
                    if (pitch > 89) pitch = 89;
                    if (pitch < -89) pitch = -89;
                } else {
                    if (!dragging_torso) drag_pan = drag_tilt = 0;
                    dragging_torso = !keys.mouse_classic;
                    if (dragging_torso) {
                        drag_pan += e.motion.xrel * 0.25f;
                        drag_tilt += e.motion.yrel * 0.5f;
                    }
                    /* torso_pan (+4, -90..90) and torso_tilt (+0, -60..60) by the mouse (0.25 degree a pixel: the
                     * port's scale) */
                    hg_axis_set(&ax[AX_TORSO_PAN], hg_axis_value(&ax[AX_TORSO_PAN]) + e.motion.xrel * 0.25f);
                    hg_axis_set(&ax[AX_TORSO_TILT], hg_axis_value(&ax[AX_TORSO_TILT]) + e.motion.yrel * 0.5f);
                }
            }
        }
        if (!run) break;
        bool typing = chat_to >= -1;
        bool capture = keys.mouse_classic && !paused && !background && input_focused && !menu && !free_cam && !typing;
        if (can_capture_mouse && capture != relative_mouse) {
            if (SDL_SetWindowRelativeMouseMode(win, capture)) relative_mouse = capture;
            else {
                fprintf(stderr, "Could not change mouse capture: %s\n", SDL_GetError());
                can_capture_mouse = false;
            }
        }
        bool hide_cursor = !paused && input_focused && !menu && !typing && (SDL_GetWindowFlags(win) & SDL_WINDOW_MOUSE_FOCUS);
        if (hide_cursor != cursor_hidden) {
            if (hide_cursor ? SDL_HideCursor() : SDL_ShowCursor()) cursor_hidden = hide_cursor;
        }
        if (sim_frame_update(&video, ren, *display, adaptive_height)) {
            fprintf(stderr, "Could not resize the mission framebuffer: %s\n", SDL_GetError());
            mission_error = 1;
            break;
        }
        Uint64 now = SDL_GetTicks();
        Uint64 elapsed = now - last;
        bool pause_audio = paused || background;
        if (pause_audio != audio_paused) {
            audio_set_paused(pause_audio);
            audio_paused = pause_audio;
        }
        const bool sim_paused = pause_audio || (!mpg && menu < 0);
        if (!input_focused || sim_paused || menu || free_cam || started != 2 || self_destruct_at || typing) {
            fire_pressed = false;
            mouse_fire = false;
            group_pressed = 0;
        }
        if (was_paused || sim_paused) {
            start += elapsed;
            if (hud_msg_at) hud_msg_at += elapsed;
            elapsed = 0;
        }
        /* Limit one frame's simulation catch-up after a stall or system suspend. */
        int elapsed_ms = (int)SDL_min(elapsed, 250u);
        float dt = elapsed_ms / 1000.0f;
        world_set_time(w, (double)(now - start) / 1000.0);
        last = now;
        static const bool no_keys[SDL_SCANCODE_COUNT];
        const bool *k = !input_focused || menu || sim_paused || typing ? no_keys : SDL_GetKeyboardState(NULL);
        bool resume_keys[SDL_SCANCODE_COUNT];
        if (!menu && !sim_paused && resume_key != SDL_SCANCODE_UNKNOWN) {
            memcpy(resume_keys, k, sizeof resume_keys);
            resume_keys[resume_key] = false;
            k = resume_keys;
        }
        if (controller.id != last_stick) {
            last_stick = controller.id;
            last_stick_tilt = last_stick_pan = 0;
        }
        hg_controller_input device = controller_read(&controller, &stick_layout,
            !menu && !sim_paused && input_focused && !free_cam && started == 2 && !typing);
        if (!sim_paused && free_cam) {
            float sp = 3000.0f * dt, fx = SDL_sinf(cam.yaw * rad), fz = SDL_cosf(cam.yaw * rad);
            if (k[SDL_SCANCODE_W] || k[SDL_SCANCODE_UP]) { cam.x += fx * sp; cam.z += fz * sp; }
            if (k[SDL_SCANCODE_S] || k[SDL_SCANCODE_DOWN]) { cam.x -= fx * sp; cam.z -= fz * sp; }
            if (k[SDL_SCANCODE_LEFT]) cam.yaw -= 90 * dt;
            if (k[SDL_SCANCODE_RIGHT]) cam.yaw += 90 * dt;
            if (k[SDL_SCANCODE_Q]) cam.y -= sp;
            if (k[SDL_SCANCODE_E]) cam.y += sp;
            cam.pitch = pitch;
        } else if (!sim_paused) {
            /* legs_pan: Left / Right (Ctrl glances); torso_pan: Comma / Period; torso_tilt: Up / Down. */
            SDL_Keymod held_mod = SDL_GetModState();
            bool turn_left = keymap_held(&keys, KEY_TURN_LEFT, k, held_mod);
            bool turn_right = keymap_held(&keys, KEY_TURN_RIGHT, k, held_mod);
            pctl.straffe_l = keymap_held(&keys, KEY_STRAFE_LEFT, k, held_mod);
            pctl.straffe_r = keymap_held(&keys, KEY_STRAFE_RIGHT, k, held_mod);
            bool look_left = keymap_held(&keys, KEY_LOOK_LEFT, k, held_mod);
            bool look_right = keymap_held(&keys, KEY_LOOK_RIGHT, k, held_mod);
            float turn = device.turn;
            if (turn_left || turn_right || pctl.straffe_l || pctl.straffe_r || look_left || look_right)
                turn = (float)turn_right - (float)turn_left;
            if (device.absolute_throttle) throttle = device.throttle;
            else if (device.throttle != 0) throttle = SDL_clamp(throttle + device.throttle * dt, 0.0f, 1.0f);
            if (!device.absolute_pan && device.pan != 0)
                hg_axis_set(&ax[AX_TORSO_PAN], hg_axis_value(&ax[AX_TORSO_PAN]) + device.pan * 90.0f * dt);
            if (!device.absolute_tilt && device.tilt != 0)
                hg_axis_set(&ax[AX_TORSO_TILT], hg_axis_value(&ax[AX_TORSO_TILT]) - device.tilt * 60.0f * dt);
            glance = (look_left ? VIEW_GLANCE_LEFT : 0) | (look_right ? VIEW_GLANCE_RIGHT : 0);
            if (vw.view == VIEW_COCKPIT) {
                if (device.hat & SDL_HAT_LEFT) glance |= VIEW_GLANCE_LEFT;
                if (device.hat & SDL_HAT_RIGHT) glance |= VIEW_GLANCE_RIGHT;
                if (device.hat & SDL_HAT_UP) glance |= VIEW_GLANCE_DOWN;
                if (device.hat & SDL_HAT_DOWN) glance |= VIEW_GLANCE_UP;
            }
            pctl.crouch = keymap_held(&keys, KEY_CROUCH, k, held_mod);
            pctl.standup = keymap_held(&keys, KEY_STAND, k, held_mod);
            /* 0x1005f85a: pickup also crouches the gear for as long as the control is held. */
            bool pickup = !mpg && pi >= 0 && us.u[pi].gm.vclass_raw == 1 && !pcp->dead && !pcp->stun &&
                          started == 2 && keymap_held(&keys, KEY_PICKUP_WEAPON, k, held_mod);
            if (pickup) pctl.crouch = 1;
            if (pcp->stun && !pg.crouched) pctl.crouch = 0;
            if (!pg.crouched) pickup_done = false;
            /* the sim's 5 ms ticks */
            tick_ms += elapsed_ms;
            /* weapon_fire: Space (KEYBOARD.MAP). The aim: along the view at the aim distance (0x100bcd98's lag, set by
             * the 150000 ray of 0x100bcf44 striking a vehicle or a structure; src/units.h units_aim_dist) */
            int trig = keymap_held(&keys, KEY_FIRE, k, held_mod) || device.fire || mouse_fire;
            if (mpg && !typing) net_auto(&us, pi, &pg, &throttle, &turn, &trig, pcp, &tgt);
            /* 0x100ba550 only runs in the powered-up state. Semicolon and keypad group keys outrank Space. */
            int held_group = 0;
            if (started != 2 || free_cam || self_destruct_at) trig = 0;
            else {
                for (hg_action group = KEY_FIRE_GROUP; group <= KEY_FIRE_GROUP_3; group++)
                    if (keymap_held(&keys, group, k, held_mod)) {
                        held_group = 1 + (group - KEY_FIRE_GROUP);
                        break;
                    }
            }
            /* the effects' harm once a frame, for the frame's ticks (0x1001c40d: dt x power, truncated) */
            int frame_ticks = tick_ms / SIM_TICK_MS;
            if (pcp->dead || (vision == VISION_IR && !(pcp->gr.head_flags & 1u)) ||
                (vision == VISION_LOW_LIGHT && !(pcp->gr.head_flags & 2u)))
                vision = VISION_NORMAL;
            world_infrared(w, vision == VISION_IR && (sw || !free_cam), frame_ticks);
            /* the analog controls once a frame with its ticks (0x10048c58; INPUTW.MAP: zoom_factor Z / Shift+Z /
             * Ctrl+Z, track_distance Z / Shift+Z, pilot_tilt and track_height Ctrl+Up / Down, eyepoint_pan
             * Ctrl+Left / Right) */
            {
                bool zoom_in = keymap_held(&keys, KEY_ZOOM_IN, k, held_mod);
                bool zoom_out = keymap_held(&keys, KEY_ZOOM_OUT, k, held_mod);
                bool up = keymap_held(&keys, KEY_LOOK_UP, k, held_mod);
                bool dn = keymap_held(&keys, KEY_LOOK_DOWN, k, held_mod);
                hg_axis_step(&ax[AX_ZOOM], frame_ticks, zoom_in, zoom_out,
                             keymap_held(&keys, KEY_ZOOM_RESET, k, held_mod) || ax_reset);
                hg_axis_step(&ax[AX_PILOT_TILT], frame_ticks, up, dn, ax_reset);
                hg_axis_step(&ax[AX_PILOT_PAN], frame_ticks, 0, 0, ax_reset);
                hg_axis_step(&ax[AX_EYE_TILT], frame_ticks, 0, 0, 0);
                hg_axis_step(&ax[AX_EYE_PAN], frame_ticks, look_right, look_left, 0);
                hg_axis_step(&ax[AX_TRACK_DIST], frame_ticks, zoom_out, zoom_in, 0);
                hg_axis_step(&ax[AX_TRACK_HEIGHT], frame_ticks, up, dn, 0);
                ax_reset = 0;
            }
            /* the player's gear: the move then the control, once a frame with the frame's ticks (0x10060296 ->
             * 0x1001f70a / 0x1001f769), as the original (src/sim.h); the power out (+0xc3d) holds it */
            if (frame_ticks) {
                pctl.throttle = throttle;
                pctl.turn = turn;
                bool pan_r = keymap_held(&keys, KEY_PAN_RIGHT, k, held_mod);
                bool pan_l = keymap_held(&keys, KEY_PAN_LEFT, k, held_mod);
                bool tilt_u = keymap_held(&keys, KEY_TILT_UP, k, held_mod);
                bool tilt_d = keymap_held(&keys, KEY_TILT_DOWN, k, held_mod);
                drag_pan = drag_tilt = 0;
                pctl.torso_pan = hg_axis_step(&ax[AX_TORSO_PAN], frame_ticks, pan_r, pan_l, 0);
                if (device.absolute_pan && !pan_r && !pan_l)
                    pctl.torso_pan = hg_axis_joystick(&ax[AX_TORSO_PAN], device.pan * 90.0f, &last_stick_pan, evc.joycenter);
                pctl.torso_tilt = hg_axis_step(&ax[AX_TORSO_TILT], frame_ticks, tilt_u, tilt_d, 0);
                if (device.absolute_tilt && !tilt_u && !tilt_d)
                    pctl.torso_tilt = hg_axis_joystick(&ax[AX_TORSO_TILT], -device.tilt * 60.0f, &last_stick_tilt, evc.joycenter);
                pctl.recoil = pcp->recoil;
                pcp->recoil = 0;
                pg.speed_factor = pcp->speed_factor;
                int stunned = pcp->stun > 0;
                if (autopilot && (turn != 0 || !(pcp->gr.head_flags & 0x10) || nav < 0)) autopilot = false;
                if (autopilot && !stunned)
                    units_autopilot(&us, w, pi, &pg, &world_mission(w)->nav[nav], &pctl.throttle, &pctl.turn);
                if (stunned) { pctl.throttle = 0; pctl.turn = 0; pctl.straffe_l = pctl.straffe_r = 0; }
                int sev = sim_gear_step_contact(&pg, &pctl, frame_ticks, started == 2 && !pcp->dead && !self_destruct_at, ground_n_at, w,
                                                units_resolve_motion, &player_motion);
                bool contact = player_motion.object >= 0 || player_motion.other >= 0;
                if (contact && !bumping && player_motion.speed > 1.0f / 3.0f) {
                    sfx_bump(player_motion.speed);
                    bumped_frame = true;
                }
                bumping = contact;
                psnd.cockpit = snd_cockpit;
                player_sounds(&psnd, sev, &pg, pcp, frame_ticks);
                if (sev & SIM_EV_SKATE_ENGAGE) {
                    throttle = 0;   /* control +8 = 0 as the wheels come down */
                    stat_result.skate_engagements++;
                }
                if (sev & SIM_EV_SKATE_ON) throttle = 0.5f;       /* then 1/128 (0x3c000000) */
                pctl.skate = pctl.jump = pctl.reverse = pctl.feet_to_torso = 0;
                pitch = -(pg.pitch.cur + pg.tilt.cur / 2);       /* the eye: the gear's pitch + the tilt / 2 (0x100373fc) */
            }
            if (mpg) {   /* the session (0x10031a86 each frame): the others' states in, ours out; the sim waits for GO */
                int clk = -1;
                mp_frame(mpg, (int)sim_ticks, &clk, &pctl);
                if (mp_ended(mpg) && !mp_started(mpg)) { run = 0; break; }
                if (tgt >= 0 && tgt < us.n && !us.u[tgt].placed) tgt = -1;
                if (clk >= 0 && !net_is_host(netg)) sim_ticks = clk;   /* a joiner runs on the master's clock */
                if (mp_take_regeneration(mpg, &pg)) {
                    lost_at = self_destruct_at = 0;
                    self_destructed = spectating = false;
                    watched_unit = tgt = stgt = reticle_hit = -1;
                    tone_lock = tone_acq = 0;
                    player_start = sim_ticks + 0x43e + rand() % 0x16a;
                    started = player_active = 0;
                    fire_pressed = mouse_fire = false;
                    group_pressed = trig_was = 0;
                    if (psnd.skate_loop) sfx_skate_stop();
                    if (psnd.jet_loop) sfx_jump_burn_end();
                    psnd = (player_sound){0};
                    throttle = pitch = 0;
                    auto_target_seen = autopilot = false;
                    pctl = (sim_control){0};
                    seeker = (combat_seeker){0};
                    aimd = (units_aimd){0};
                    hg_axes_init(ax);
                    views_init(&vw, 0);
                    radar_init(&rdr);
                    radar_load_hud(&rdr, game);
                    if (hd) hud_set_gear(hd, a, &pcp->gr, pcp->sel);
                }
                const char *mm = mp_message(mpg);
                if (mm) display_message(mm, now);
                if (!mp_started(mpg)) { tick_ms = 0; frame_ticks = 0; }
                if (mp_ended(mpg) && !end_at) end_at = sim_ticks + 0x16a;
            }
            world_lights_tick(w, frame_ticks);   /* 0x1004b193: the point lights age by the frame's ticks */
            /* the animations once a frame (0x10013d53, src/units.h units_animate): the player's pose gives the eye
             * (0x100373fc: the eye object's place plus its own offset's y), its foot-downs AFXHGWKL, its falls AFXHGFLS */
            if (frame_ticks && pi >= 0) {
                us.u[pi].s = pg;
                if (pickup && !pickup_done && units_pickup_weapon(&us, w, &fx, pi)) {
                    pickup_done = true;
                    if (hd) hud_set_gear(hd, a, &pcp->gr, pcp->sel);
                    sfx_flat("AFXHDWPS", 0, 0, 0x50);
                }
                int aev = units_animate(&us, a, frame_ticks, &pctl);
                pg.body = us.u[pi].s.body;
                pg.legs_gone = us.u[pi].s.legs_gone;
                if (aev & 1) sfx_footstep(pg.x, pg.y, pg.z, snd_cockpit);
                if (aev & 2) sfx_fall();
            }
            if (frame_ticks) effects_splash(&fx, frame_ticks);
            units_goal goals[16];
            if (frame_ticks) {
                if (obj.player_running && !pcp->dead) {
                    if (tgt >= 0 && tgt < us.n && target_ok(&us, pi, tgt, -1))
                        units_track_contact(&us, w, pi, OBJT_VEHICLE, tgt);
                    if (stgt >= 0 && target_ok_s(&us, pi, stgt, -1, NULL))
                        units_track_contact(&us, w, pi, OBJT_STRUCTURE, stgt);
                    if (objectives_visit_nav(&obj, &ow, us.pgroup, nav)) {
                        if (autopilot) {
                            nav = next_route_nav(&obj, world_mission(w), nav);
                            if (nav < 0) { autopilot = false; throttle = 0; }
                        } else nav = next_nav(world_mission(w), nav, 1);
                    }
                }
                units_goals(goals, has_mtbl ? &obj : NULL, &us, w);
                units_frame(&us);
            }
            if (frame_ticks && parts) {
                part_view pv;
                memset(&pv, 0, sizeof pv);
                pv.cam = cam;
                pv.w = video.hud_width; pv.h = SIM_HEIGHT;
                pv.far = world_far(w);
                pv.camdist = stand * 5.0f * 4.0f;   /* 0x101316dc = the gear's +0x53c x 5 (0x100eb74c) x 4 */
                pv.outside = free_cam || vw.view == VIEW_TRACK;
                pv.zoom = vw.zoom;
                pv.software = sw;
                pv.ctx = &bt;
                pv.blocked = part_blocked;
                particles_set_view(parts, &pv);
            }
            for (; tick_ms >= SIM_TICK_MS; tick_ms -= SIM_TICK_MS) {
                /* the gear moves once its engine runs (0x10060491 zeroes the speeds below state 2) */
                unit *pu = &us.u[pi];
                pu->s = pg;
                pu->target = tgt;
                float aim_yaw, aim_pitch;
                units_weapon_angles(pu, &aim_yaw, &aim_pitch);
                float hr = aim_yaw * rad, pr = aim_pitch * rad;
                float eye[3] = {pg.x + eye_fwd * SDL_sinf(hr), pg.y + eye_up, pg.z + eye_fwd * SDL_cosf(hr)};
                if (pu->gm.found_eye) units_eye(pu, eye);
                float dir[3] = {SDL_sinf(hr) * SDL_cosf(pr), SDL_sinf(pr), SDL_cosf(hr) * SDL_cosf(pr)};
                float far_[3] = {eye[0] + dir[0] * 150000, eye[1] + dir[1] * 150000, eye[2] + dir[2] * 150000};
                float at = 2, aim[3];
                int az;
                /* the aim distance (0x100bcd98, units_aim_dist): a vehicle or structure first on the ray */
                int hv = battle_hit(&bt, pi, eye, far_, &at, &az);
                if (hv >= 0 && hv < STATIC_ID && battle_ground_hit(&bt, eye, far_, &at)) hv = -1;
                reticle_hit = at <= 1 ? hv : -1;
                float ad = units_aim_dist(&aimd, (int)sim_ticks, hv >= 0 && hv < STATIC_ID && at <= 1 ? at * 150000.0f : -1.0f);
                pu->aim_dist = ad;
                for (int q = 0; q < 3; q++) aim[q] = eye[q] + dir[q] * ad;
                memcpy(aim_pt, aim, sizeof aim_pt);
                int trigger = 0;
                int group_key = group_pressed ? group_pressed : held_group;
                if (group_key) {
                    if (group_key == 1 || combat_select_group(pcp, group_key - 2)) trigger = COMBAT_FIRE_GROUP;
                } else if (trig || fire_pressed) {
                    trigger = pcp->fire_all ? COMBAT_FIRE_GROUP : COMBAT_FIRE_SINGLE;
                }
                /* the seeker (0x100bc861): guided shots home only when fired locked; the tones (0x10021a8d, cockpit
                 * view, the engine running): AFXHDMLD as it starts acquiring, AFXHDMLG once locked (the slot ready) */
                {
                    int sl = pcp->sel;
                    int weapon_valid = sl >= 0 && sl < pcp->gr.nweapons;
                    int ty = weapon_valid ? pcp->gr.weapon[sl].type : -1;
                    float distance = 0, yaw = 0, elevation = 0;
                    int candidate = stgt >= 0 ? STRUCT_ID + stgt : tgt;
                    float point[3];
                    int has = battle_target_pos(&bt, candidate, point);
                    if (has) distance = sim_target_geometry(&pg, point, &yaw, &elevation);
                    float twist = pg.twist.cur;
                    const gearmodel *model = &us.u[pi].gm;
                    int root = model->nparts ? toupper((unsigned char)model->part[0].model[0]) : 0;
                    if ((pg.vclass == 1 || pg.vclass == 9) && root != 'S')
                        twist *= 1.5f / ((vw.zoom - 1.0f) * 1.5f + 1.0f);   /* 0x100bcae4 */
                    combat_seeker_tick(&seeker, ty, has, distance, remainderf(yaw - twist, 360.0f), elevation, 0, 1);
                    pcp->lock = seeker.locked ? candidate : -1;
                    if (!seeker.locked) {
                        tone_lock = 0;
                        if (!seeker.acquiring) tone_acq = 0;
                        else if (!tone_acq && started == 2 && snd_cockpit) { tone_acq = 1; sfx_flat("AFXHDMLD", 0, -5000, 0x32); }
                    } else if (!tone_lock && weapon_valid && pcp->state[sl] == 1 && started == 2 && snd_cockpit) {
                        tone_lock = 1;
                        sfx_flat("AFXHDMLG", 0, 5000, 0x32);
                    }
                }
                /* Treat a complete tap between frames as a one-tick pull. */
                if (fire_pressed || group_pressed) pcp->trigger_was = 0;
                if (trigger && (fire_pressed || group_pressed || !trig_was) && pcp->state[pcp->sel] < 0 && !pcp->dead)
                    sfx_flat("AFXWPMTY", -1000, 0, 0x32);
                trig_was = trigger;
                fire_pressed = false;
                group_pressed = 0;
                unsigned serial_before = shots.serial;
                pcp->recoil_enabled = pctl.throttle >= 0.5f && !pg.skating;
                if (!self_destruct_at)
                    combat_weapons_tick(pcp, pi, trigger, eye, aim, mc.gm ? gear_mount : NULL, &mc, &shots);
                /* Register the shot before it can hit, including missiles that hit on their first tick. */
                if (shots.serial != serial_before) views_note_missiles(&vw, &shots, pi);
                if (mpg) mp_tick(mpg, &shots, aim);
                units_ai_tick(&us, w, goals, &shots);
                for (int ru, rc; units_take_reply(&us, &ru, &rc);) squad_code(&us, ru, rc);
                combat_shots_tick(&shots, &cw);
                effects_tick(&fx, 1);
                sim_ticks++;
                if (parts) {
                    /* Local elapsed simulation ticks are monotonic even when a LAN guest resyncs its mission clock. */
                    bt.particle_clock++;
                    particle_phase += SIM_TICK_MS * PART_UPDATE_HZ;
                    if (particle_phase >= 1000) {
                        particle_phase -= 1000;
                        sample_particle_trails(&bt, trails, bt.particle_clock - particle_sample);
                        particle_sample = bt.particle_clock;
                    }
                }
                if (!pcp->dead && self_destruct_at && sim_ticks > self_destruct_at) {
                    pcp->dead = 1;
                    self_destructed = true;
                    on_killed(&bt, pi, pi);
                }
                if (has_mtbl && outcome == GROUP_RUNNING && (multiplayer_goals || !(mpg && mp_has_starts(mpg)))) {
                    outcome = multiplayer_goals ? mp_goals_tick(mpg, (int)sim_ticks) :
                              objectives_tick(&obj, (int)sim_ticks, &ow, objective_group);
                    if (outcome != GROUP_RUNNING) {
                        fprintf(stderr, "mission %s\n", outcome == GROUP_WON ? "accomplished" : "failed");
                        /* the group's result voice (0x100680d0): won the MTBL's +0xa, lost its +0x15, out of
                         * time "BET68" (not in the archive: silent) */
                        const mission_mtbl *mt = &world_mission(w)->mtbl[objective_group];
                        char vn[16];
                        snprintf(vn, sizeof vn, "%s", outcome == GROUP_WON ? mt->ok_voice :
                                 outcome == GROUP_LOST ? mt->fail_voice : "BET68");
                        voice_side(vn, player_faction);
                        radio_say(&rd, vn, NULL);
                        if (!end_at) end_at = sim_ticks + 0x16a;
                        result = outcome == GROUP_WON;
                    }
                }
                /* the player's gear destroyed (0x1005ca49): alone (single player) it is a wreck at once (state 5) and
                 * 0x100620b8 holds view 4 (0x10037c73, the camera rising over it) for 0x389 ticks, then sets 0x10148e1c,
                 * with which 0x1003ad72 starts the end ("Exiting Mission Area...", 0x16a ticks); the view stays. In a
                 * network game it goes to state 4: 0x10148e1c at once and the track view (0x1003719d(1)), whose
                 * eyepoint then turns by itself (0x10036ea6 case 1: the frame's ticks x 0x100eb72c) */
                if (pcp->dead && !lost_at) {
                    bool track_wreck = mpg || self_destructed;   /* The self-destruct also enters original state 4. */
                    lost_at = track_wreck ? sim_ticks : sim_ticks + 0x389;
                    vw.view = track_wreck ? VIEW_TRACK : VIEW_RISE;
                }
                if (multiplayer_goals && lost_at && !end_at && sim_ticks - lost_at >= 0x43e) spectating = true;
                if (!multiplayer_goals && pcp->dead && !end_at && sim_ticks >= lost_at) end_at = sim_ticks + 0x16a;
                if (mpg && end_at) mp_end(mpg);
                /* an enemy vehicle destroyed: the computer names its kind (0x10059e9d: classes 1 gear, 3, 4 (2
                 * reads as 4) vehicle, 5 / 8 aircraft, 10; infantry say nothing) */
                for (int i = 0; i < us.n && i < UNITS_MAX && pi >= 0; i++) {
                    unit *u = &us.u[i];
                    if (!u->cb.dead) {
                        was_dead[i] = 0;
                        continue;
                    }
                    if (was_dead[i]) continue;
                    was_dead[i] = 1;
                    if (u->gm.vclass == 9) {
                        static const char *const death[] = {"AFXINFD1", "AFXINFD2", "AFXINFD3"};
                        sfx_at(death[hg_rand(3)], u->s.x, u->s.y, u->s.z, 0, 0x50);
                        continue;
                    }
                    /* its death (state 4): a gear's (0x10060491 -> 0x100533d2) the gear death effect, then 0x712
                     * ticks of burning, debris among it; other vehicles' (0x1002b87a) the burning alone */
                    if (u->gm.vclass == 1 && fx_play(0x24, u->s.x, u->s.y, u->s.z, -1, 0))
                        world_add_light(w, u->s.x, u->s.y, u->s.z, gear_effect[0x24].gate);
                    effects_wreck(&fx, u->s.x, u->s.y, u->s.z);
                    if (u->side == us.u[pi].side || u->side >= 2) continue;
                    int c = u->gm.vclass == 2 ? 4 : u->gm.vclass;
                    int subj = c == 1 ? 0x22 : c == 3 ? 0x23 : c == 4 ? 0x24 : c == 5 || c == 8 ? 0x25 : c == 10 ? 0x26 : -1;
                    if (subj >= 0) computer_say(&rd, player_faction, subj, -1);
                }
            }
            if (frame_ticks && parts) {
                for (int i = 0; i < us.n; i++) {
                    unit *u = &us.u[i];
                    float at[3];
                    if (u->footstep && units_sole(u, 0, at)) {
                        const float velocity[3] = {u->s.vx, u->s.vy, u->s.vz};
                        particles_footstep(parts, bt.particle_clock, i, at, velocity);
                    }
                }
                particles_frame(parts, bt.particle_clock, part_effect, NULL);
            }
            /* the mission's end (0x1003ad72): once the player's group is decided (0x10131968) or its gear is gone,
             * "Exiting Mission Area..." shows and the sim ends 0x16a ticks later (a port choice beyond that: the
             * last voice is let finish) */
            radio_tick(&rd);
            if (end_at) {
                snprintf(hud_msg, sizeof hud_msg, "Exiting Mission Area...");
                hud_msg_at = now;
                if (sim_ticks >= end_at && !radio_active(&rd)) run = 0;
            }
            /* the view (0x10036ea6) */
            {
                /* the eye (0x100373fc): the heading plus the twist, the gear's pitch plus half the tilt */
                float vyaw = sim_gear_view_yaw(&pg);
                float eye[3] = {pg.x + eye_fwd * SDL_sinf(vyaw * rad), pg.y + eye_up, pg.z + eye_fwd * SDL_cosf(vyaw * rad)};
                if (us.u[pi].gm.found_eye) { units_eye(&us.u[pi], eye); eye_up = eye[1] - pg.y; }
                const combat_shot *ms = views_follow_missile(&vw, &shots);
                if (vw.view == VIEW_RISE) {
                    views_rise(&vw, (int)sim_ticks, frame_ticks, eye, pg.heading, &cam);
                } else if (ms) {
                    float mp[3] = {ms->x, ms->y, ms->z}, mv[3] = {ms->vx, ms->vy, ms->vz};
                    views_ordinance(mp, mv, &cam);
                    if (vw.was != VIEW_ORDINANCE) vw.zoom2 = 2.0f;   /* 0x1003754a: 0x10110408 = 2 */
                    vw.was = VIEW_ORDINANCE;
                } else if (vw.view == VIEW_TRACK && pi >= 0) {
                    /* the track view round the eye point (0x10036ea6 case 1): the frame's ticks x track_distance /
                     * track_height / eyepoint_pan / 181, the eyepoint's tilt as it stands */
                    if (watched_unit >= 0 && (!us.u[watched_unit].placed || us.u[watched_unit].cb.dead)) {
                        watched_unit = mp_next_spectator_target(mpg, watched_unit);
                        vw.was = -1;
                    }
                    const unit *pu = &us.u[watched_unit >= 0 ? watched_unit : pi];
                    if (watched_unit >= 0) units_eye(pu, eye);
                    float t181 = (float)frame_ticks / 181.0f;
                    float pan = lost_at && sim_ticks >= lost_at && !spectating ?
                                (float)frame_ticks * 0.25f : t181 * hg_axis_value(&ax[AX_EYE_PAN]);
                    views_track(&vw, (int)sim_ticks, eye, pu->s.heading, pu->gm.stand, eye[1] - pu->s.y,
                                watched_unit >= 0 && pu->s.crouched, battle_ground_h, w,
                                t181 * hg_axis_value(&ax[AX_TRACK_DIST]), t181 * hg_axis_value(&ax[AX_TRACK_HEIGHT]),
                                hg_axis_value(&ax[AX_EYE_TILT]), pan, &cam);
                } else {
                    vw.pilot_tilt = hg_axis_value(&ax[AX_PILOT_TILT]);
                    vw.pilot_pan = hg_axis_value(&ax[AX_PILOT_PAN]);
                    views_cockpit(&vw, (int)sim_ticks, eye, vyaw, pitch, glance, &cam);
                    cam.roll = units_eye_roll(&us.u[pi]);   /* 0x100373fc / 0x100eb744 */
                }
                /* 0x100371d9: the zoom (AFXHDZMI as it changes) */
                if (views_zoom(&vw, hg_axis_value(&ax[AX_ZOOM]))) sfx_flat("AFXHDZMI", -2500, 0, 0x50);
                cam.fov = views_fov(90.0f, vw.zoom);
                /* the radar's step (0x100878fc): into the map the HUD goes off, AFXHDSAT and report 0x27; out of it
                 * the HUD back and AFXHDSAT */
                int rev = radar_step(&rdr, pcp->dead);
                if (rev == 3) { sfx_flat("AFXHDSAT", 0, 0, 0x50); computer_say(&rd, player_faction, 0x27, -1); }
                if (rev == 5) sfx_flat("AFXHDSAT", 0, 0, 0x50);
            }
            /* the player's gear starts up (0x100620b8 state 0: AFXHGENG at -20 dB, then after 0x43e ticks and a random
             * part, state 2 and AFXHBEEP; till then it neither moves nor turns) */
            sfx_listener(cam.x, cam.y, cam.z, cam.yaw);
            snd_cockpit = !free_cam && vw.view == VIEW_COCKPIT;   /* 0x101316ec: 0 the cockpit */
            if (!started) { started = 1; sfx_flat("AFXHGENG", -2000, 0, 0x32); }
            if (started == 1 && sim_ticks > player_start) { started = 2; player_active = 1; obj.player_running = 1; sfx_flat("AFXHBEEP", 0, 0, 0x32); }
        }
        if (!mpg && units_drop_damaged_weapons(&us, w, &fx, pi)) {
            if (hd) hud_set_gear(hd, a, &pcp->gr, pcp->sel);
            sfx_flat("AFXHDWPS", 0, 0, 0x50);
        }
        Uint64 render_begin = SDL_GetTicksNS();
        units_update(&us, w, &fx);
        {
            /* the near plane (camera +0x3c): the 640-wide view's 161, 8 in the track view (view mode 1) */
            int cockpit = !free_cam && vw.view == VIEW_COCKPIT && rdr.mode != 4;
            world_set_near(w, !free_cam && vw.view == VIEW_TRACK ? 8.0f : 0.0f);
            if (pi >= 0) views_player_parts(w, &us.u[pi], 1, cockpit);
        }
        {
            /* shots in flight: projectiles as their kind's model (world_set_shots: turned as fired, a guided one
             * along its motion each tick); the beams and the trails are the particle engine's (particles_draw) */
            static world_shot ws[COMBAT_MAX_SHOTS];
            int nw = 0;
            for (int i = 0; i < COMBAT_MAX_SHOTS; i++) {
                const combat_shot *p = &shots.shot[i];
                if (!p->active) continue;
                int kind = gear_weapon_stat[p->type].kind;
                if (world_has_shot_model(w, kind)) {
                    int guided = p->target >= 0;
                    if (guided) {
                        float d[3] = {p->vx, p->vy, p->vz};
                        world_shot_matrix(d, 1, shot_m[i]);
                    } else if (p->serial != shot_model_serial[i]) {
                        /* the direction it was fired in: its velocity less the gravity of the ticks flown */
                        float d[3] = {p->vx - p->ax * (float)p->age, p->vy - p->ay * (float)p->age,
                                      p->vz - p->az * (float)p->age};
                        world_shot_matrix(d, 0, shot_m[i]);
                    }
                    shot_model_serial[i] = p->serial;
                    ws[nw].kind = kind;
                    ws[nw].x = p->x; ws[nw].y = p->y; ws[nw].z = p->z;
                    memcpy(ws[nw].m, shot_m[i], sizeof ws[nw].m);
                    nw++;
                    continue;
                }
            }
            world_set_shots(w, ws, nw);
            if (video.gpu) raster_gpu_begin(video.gpu);
            if (rdr.mode == 4) {
                world_draw_map(w, rt, pg.x, pg.z, (float)radar_range(&rdr));
            } else {
                if (vision == VISION_LOW_LIGHT && !free_cam) world_draw_low_light(w, rt, &cam);
                else {
                    world_draw(w, rt, &cam);
                    if (evc.shadows) draw_vehicle_shadows(w, rt, &cam, &us, snd_cockpit);
                }
                units_set_view(&us, &cam, video.hud_width, SIM_HEIGHT, world_far(w));
                if (parts) particles_draw(parts, rt, &cam, world_palette(w), sw ? NULL : part_texture, w);
                /* F9: project each visible part in its damage zone colour. */
                if (td_on && show_hud && rdr.hud && started == 2 && !free_cam) {
                    int ids[GEARMODEL_MAX + 1], n = 0;
                    unsigned char col[GEARMODEL_MAX + 1];
                    if (tgt >= 0 && tgt < us.n) {
                        const unit *tu = &us.u[tgt];
                        for (int k = 0; k < tu->gm.nparts && n < GEARMODEL_MAX; k++)
                            if (tu->obj[k] >= 0) {
                                ids[n] = tu->obj[k];
                                col[n++] = combat_zone_colour(&tu->cb, tu->gm.part[k].zone);
                            }
                    } else if (stgt >= 0 && stgt < sts.n && !sts.s[stgt].dead && sts.s[stgt].inst >= 0) {
                        ids[n] = sts.s[stgt].inst; col[n++] = 0x17;
                    }
                    if (n) world_draw_wireframe(w, rt, &cam, ids, col, n);
                }
            }
        }
        if (video.gpu && !raster_gpu_end(video.gpu, &video.gpu_view, rt)) {
            fprintf(stderr, "GPU mission frame failed: %s\n", SDL_GetError());
            mission_error = 1;
            break;
        }
        uint32_t *pixels = rt->color;
        if (video.resolved) {
            raster_resolve_4x(rt, video.resolved);
            pixels = video.resolved;
        }
        bool message_visible = hud_msg[0] && ((hud_msg_at && now - hud_msg_at < 5000) || sim_ticks < hud_msg_until);
        bool spectator_hint = spectating && !end_at && !menu;
        bool hud_visible = hd && (show_hud || menu < 0 || paused || typing || (mpg && message_visible) || spectator_hint);
        SDL_FRect mfd_rect = {0};
        if (hud_visible) {
            static hud_state hs;
            const mission *msn = world_mission(w);
            hud_state_simple(&hs, free_cam ? cam.yaw : pg.heading, 0);
            /* the speed readout: |velocity| (units per tick) x 6 x 1.38, truncated, negative backward (0x100b336b) */
            hs.kph = (float)abs(sim_gear_kph(&pg));
            hs.skating = pg.skating && !spectating;
            hs.backward = pg.speed < 0;
            hs.throttle = throttle;
            /* Advance the waypoint marker at 30 fps on the mission clock. */
            hs.frame = (int)((int64_t)sim_ticks * SIM_TICK_MS * 30 / 1000);
            hs.hud_original = (*display & DISPLAY_ORIGINAL_HUD) != 0;
            hs.layout = rdr.layout;
            hs.inset_radar = opts.dif[9] != 0;
            int mfd_mode = rdr.layout.mfd[MFD_SPEED];
            bool inset_active = (mfd_mode >= MFD_REAR && mfd_mode <= MFD_DOWN) || mfd_mode == MFD_ORDNANCE;
            if (inset_active && show_hud && rdr.hud && rdr.mode != 4 && !free_cam && pi >= 0) {
                float yaw = sim_gear_view_yaw(&pg) * rad;
                float eye[3] = {pg.x + eye_fwd * SDL_sinf(yaw), pg.y + eye_up, pg.z + eye_fwd * SDL_cosf(yaw)};
                if (us.u[pi].gm.found_eye) units_eye(&us.u[pi], eye);
                float bounds[4];
                hud_inset_rect(video.hud_width, hs.hud_original, video.height >= 1080, bounds);
                SDL_FRect rect = {SDL_roundf(bounds[0] * video.width), SDL_roundf(bounds[1] * video.height),
                                  SDL_max(1.0f, SDL_roundf(bounds[2] * video.width)),
                                  SDL_max(1.0f, SDL_roundf(bounds[3] * video.height))};
                hs.inset_camera = draw_mfd_camera(&inset, ren, video.gpu, rect, rt->sample_scale, w, &us, pi, &pg, evc.shadows,
                                                  eye, mfd_mode, views_last_missile(&vw, &shots),
                                                  vw.view == VIEW_COCKPIT, vw.view == VIEW_TRACK ? 8.0f : 0.0f);
                if (hs.inset_camera) {
                    mfd_rect = rect;
                    if (mfd_mode == MFD_COCKPIT) {
                        float x, y;
                        hs.inset_ret_on = world_project(&inset.cam, inset.width, inset.height,
                                                        aim_pt[0], aim_pt[1], aim_pt[2], &x, &y);
                        hs.inset_ret_x = x * HUD_MFD_W / inset.width;
                        hs.inset_ret_y = y * HUD_MFD_H / inset.height;
                    }
                }
            }
            hs.armor = pcp->armor; hs.internal = pcp->internal; hs.ztotal = pcp->ztotal;
            hs.selected = pcp->sel;
            for (int i = 0; i < GEAR_MAX_WEAPONS; i++) {
                hs.ammo[i] = pcp->ammo[i] > 0 ? pcp->ammo[i] : 0;
                hs.gone[i] = i < pcp->gr.nweapons && pcp->zone_gone[pcp->gr.weapon[i].kind > 0 &&
                             pcp->gr.weapon[i].kind <= GEAR_ZONES ? pcp->gr.weapon[i].kind - 1 : 0] &&
                             pcp->gr.weapon[i].kind >= 9;
            }
            /* the message box: the player's group's first shown, open, mandatory objective (0x100b1c8f); its label by
             * the objective's order byte: 1 "Primary: ", 8 "Return: ", else "Secondary: " */
            if (has_mtbl)
                for (int k = 0; k < msn->mtbl[objective_group].nobj; k++) {
                    const mission_objective *ob = &msn->mtbl[objective_group].obj[k];
                    int stt = obj.st[objective_group][k].state;
                    if (!obj.st[objective_group][k].visible || stt == OBJ_DONE || stt == OBJ_FAILED || !ob->must) continue;
                    hs.obj_label = ob->order == 1 ? "Primary: " : ob->order == 8 ? "Return: " : "Secondary: ";
                    hs.obj_text = ob->text;
                    break;
                }
            /* the opened message box: a radio menu (0x100636da in window 15, src/hud.c radio_menu): the mission
             * channel's three entries each with a spacer row; a squad channel's six orders and the exit item */
            hs.menu_style = 0;
            if (menu < 0) escmenu_fill(&hs, menu, &ev);
            else if (menu == 1) {
                hs.box_open = 1;
                hs.menu_title = "MISSION CHANNEL";
                hs.nmenu = 6;
                for (int sl = 0; sl < 3; sl++) {
                    int k = has_mtbl ? objectives_radio_slot(&obj, objective_group, sl) : -1;
                    hs.menu[2 * sl].type = HUD_MENU_ITEM;
                    hs.menu[2 * sl].text = k >= 0 ? msn->mtbl[objective_group].obj[k].text : "NO MESSAGE";
                    hs.menu[2 * sl + 1].type = HUD_MENU_SPACER;
                    hs.menu[2 * sl + 1].text = NULL;
                }
            } else if (menu > 1) {
                /* the squad mate channels' menus (0x101063b4 ..: six items and "(Esc to exit)") */
                static const char *const orders[6] = {"Attack My Target", "Flank my target", "Defend my target",
                    "Scout my target", "Get to cover", "Return to Formation"};
                static char title[32];
                snprintf(title, sizeof title, "SQUAD MATE %d CHANNEL", menu - 1);
                hs.box_open = 1;
                hs.menu_title = title;
                hs.nmenu = 7;
                for (int i = 0; i < 6; i++) { hs.menu[i].type = HUD_MENU_ITEM; hs.menu[i].text = orders[i]; }
                hs.menu[6].type = HUD_MENU_EXIT;
                hs.menu[6].text = "(Esc to exit)";
            }
            if (show_obj == 1 && has_mtbl && !menu) {
                hs.objlist = 1;
                hs.nobjl = 0;
                for (int k = 0; k < msn->mtbl[objective_group].nobj && hs.nobjl < HUD_MAX_OBJECTIVES; k++) {
                    const mission_objective *ob = &msn->mtbl[objective_group].obj[k];
                    unsigned ty = objectives_type(&obj, objective_group, k);
                    if (!obj.st[objective_group][k].visible || (ty >= 0x8000 && ty <= 0x8002)) continue;
                    hs.objl[hs.nobjl].order = ob->order;
                    hs.objl[hs.nobjl].text = ob->text;
                    hs.objl[hs.nobjl].state = obj.st[objective_group][k].state;
                    hs.nobjl++;
                }
                /* the time line: running, the time elapsed (no limit) or remaining as hh:mm:ss.ss (0x100b13bb); decided,
                 * "Completed at" / "Incompleted at" / "Out of time at" hh:mm:ss (0x100b143b) */
                static char tl[64];
                int gs = obj.gstate[objective_group];
                if (gs == GROUP_RUNNING) {
                    long t = msn->mtbl[objective_group].limit < 1 ? sim_ticks - (long)obj.gstart[objective_group] * 0xb5
                                                    : ((long)msn->mtbl[objective_group].limit + obj.gstart[objective_group]) * 0xb5 - sim_ticks;
                    if (t < 0) t = 0;
                    long hh = t / 0x9f150, mm = (t % 0x9f150) / 0x2a6c;
                    snprintf(tl, sizeof tl, "%s%02ld:%02ld:%05.2f", msn->mtbl[objective_group].limit < 1 ? "Elapsed Time: " : "Time remaining: ",
                             hh, mm, (double)(t % 0x9f150 - mm * 0x2a6c) / 181.0);
                } else {
                    int e = obj.gend[objective_group];
                    snprintf(tl, sizeof tl, "%s%02d:%02d:%02d", gs == GROUP_WON ? "Completed at " : gs == GROUP_LOST ? "Incompleted at " :
                             "Out of time at ", e / 3600, e % 3600 / 60, e % 60);
                }
                hs.time_line = tl;
            }
            if (mpg && !menu && mp_started(mpg)) {
                if (show_obj == 2) {
                    for (int i = 0; i < mp_score_count(mpg) && hs.nscores < HUD_MAX_SCORES; i++) {
                        int points;
                        const char *name = mp_score_entry(mpg, i, &points);
                        if (!name) continue;
                        hs.scores[hs.nscores].name = name;
                        hs.scores[hs.nscores++].points = points;
                    }
                } else if (!show_obj && !pcp->dead) {
                    hs.show_kills = 1;
                    hs.kills = mp_score(mpg, mp_slot(mpg));
                }
            }
            /* the reticle at the aim point (0x10055de4), its shape by the selected weapon (0x1005413c) */
            float sx = 0, sy = 0;
            hs.ret_on = !free_cam && world_project(&cam, video.hud_width, SIM_HEIGHT, aim_pt[0], aim_pt[1], aim_pt[2], &sx, &sy);
            hs.ret_x = sx; hs.ret_y = sy;
            if (!free_cam && snd_cockpit && rdr.mode != 4 && started == 2 && !pcp->dead &&
                (pcp->gr.pilot & PILOT_BIT(PILOT_AUTO_MISSILE))) {
                /* The last flying hostile missile in pool order supplies the HUD mark (0x1001a8f4 / 0x100566f1). */
                for (int i = COMBAT_MAX_SHOTS - 1; i >= 0; i--) {
                    const combat_shot *p = &shots.shot[i];
                    if (!p->active || p->owner < 0 || p->owner >= us.n || us.u[p->owner].side != 1) continue;
                    int kind = gear_weapon_kind(p->type);
                    if (kind != 0x3e && kind != 0x3f) continue;
                    hs.missile_on = world_project(&cam, video.hud_width, SIM_HEIGHT, p->x, p->y, p->z,
                                                  &hs.missile_x, &hs.missile_y);
                    break;
                }
            }
            if (tgt >= 0 && (tgt >= us.n || us.u[tgt].cb.dead)) tgt = -1;
            if (stgt >= 0 && !target_ok_s(&us, pi, stgt, -1, NULL)) stgt = -1;
            {
                int slot = pcp->sel;
                int selected = slot >= 0 && slot < pcp->gr.nweapons;
                int weapon = selected ? pcp->gr.weapon[slot].type : -1;
                float point[3], distance = 0, yaw = 0, elevation = 0;
                int has = battle_target_pos(&bt, stgt >= 0 ? STRUCT_ID + stgt : tgt, point);
                if (has) distance = sim_target_geometry(&pg, point, &yaw, &elevation);
                hs.ret_shape = hud_reticle_shape(weapon, selected && pcp->state[slot] == 1, seeker.locked, has,
                                                 distance, remainderf(yaw - pg.twist.cur, 360.0f), elevation);
            }
            int target_id = stgt >= 0 ? STRUCT_ID + stgt : tgt;
            if (target_id != last_target) {
                last_target = target_id;
                acquired_at = sim_ticks;
            }
            hs.tgt_acquire = SDL_clamp(1.0f - (sim_ticks - acquired_at) / 60.0f, 0.0f, 1.0f);
            if (stgt >= 0) {
                float centre[3];
                float radius = world_object_sphere(w, sts.s[stgt].inst, centre);
                const mission_target *g = &msn->tgt[stgt];
                int sd = g->team < 0 || g->team >= 64 ? 2 : msn->team_side[g->team];
                hs.tgt = 1;
                hs.tgt_name = g->name;
                hs.tgt_side = sd == us.u[pi].side ? 0 : sd >= 2 ? 2 : 1;
                hs.tgt_bearing = bearing(pg.x, pg.z, centre[0], centre[2], pg.heading);
                target_bracket(&hs, &cam, video.hud_width, centre, radius);
            } else if (tgt >= 0) {
                const unit *t = &us.u[tgt];
                float y = t->s.y - ((t->s.body & ANIM_DOWN) ? t->s.stand : 0.0f);
                const float centre[3] = {t->s.x, y, t->s.z};
                hs.tgt = 1;
                hs.tgt_name = t->cb.gr.display_name[0] ? t->cb.gr.display_name : t->gear;
                hs.tgt_side = t->side == us.u[pi].side ? 0 : t->side >= 2 ? 2 : 1;
                hs.tgt_bearing = bearing(pg.x, pg.z, centre[0], centre[2], pg.heading);
                target_bracket(&hs, &cam, video.hud_width, centre, t->gm.stand);
            }
            /* the nav */
            if (nav >= 0 && nav < msn->nnav) {
                const mission_nav *v = &msn->nav[nav];
                int f;
                float gy = v->y != 0 ? v->y : world_ground_height(w, v->x, v->z, &f);
                hs.nav = 1;
                hs.nav_name = v->name;
                hs.nav_seen = nav < 0x80 && (obj.nav_seen[nav] & 1);
                hs.nav_bearing = bearing(pg.x, pg.z, v->x, v->z, pg.heading);
                float dx = v->x - pg.x, dz = v->z - pg.z;
                hs.nav_range = SDL_sqrtf(dx * dx + dz * dz) / 100.0f;   /* 100 units a metre (0x10101204) */
                float nx, ny;
                hs.nav_in_view = world_project(&cam, video.hud_width, SIM_HEIGHT, v->x, gy, v->z, &nx, &ny);
                hs.nav_x = nx; hs.nav_y = ny;
            }
            /* the radar's contacts, turned into the gear's frame (0x10088037): the player's group's shown navs
             * (0x100889c9), then the vehicles and structures (0x100882b3), the target / nav on top (0x100885f3) */
            {
                float hr = rdr.mode == 4 ? 0.0f : pg.heading * rad;
                float c = SDL_cosf(hr), sn = SDL_sinf(hr);
                for (int i = 0; i < msn->nnav && hs.ncontacts < HUD_MAX_CONTACTS; i++) {
                    const mission_nav *v = &msn->nav[i];
                    if (v->group != 0 || !v->visit) continue;
                    float dx = v->x - pg.x, dz = v->z - pg.z;
                    if (i == nav) hs.nav_contact = hs.ncontacts;
                    hs.contact[hs.ncontacts].x = dx * c - dz * sn;
                    hs.contact[hs.ncontacts].z = dx * sn + dz * c;
                    hs.contact[hs.ncontacts].kind = i < 0x80 && (obj.nav_seen[i] & 1) ? HUD_RADAR_NAV_SEEN : HUD_RADAR_NAV;
                    hs.ncontacts++;
                }
                /* a vehicle shows with +0x18 & 0x1400 (its GPS +0x1a) and none of 0x800 / 0x4000 / 0x16: 0x10 is
                 * set while it is powered down (modes 10 / 11, 0x1000d9de; state 3, 0x10060491), 2 / 4 once
                 * destroyed; its shape by its side (0 HRHFRGPN, 1 HRHENGPN, 2 HRHNEGPN) */
                for (int i = 0; i < us.n && hs.ncontacts < HUD_MAX_CONTACTS; i++) {
                    if (rdr.mode == 4 && i != tgt) continue;
                    const unit *u = &us.u[i];
                    if (i == pi || u->cb.dead || !u->placed) continue;
                    unsigned vf = u->gps >= 0 && u->gps < msn->ngps ? msn->gps[u->gps].vflags : 0x400;
                    if (!(vf & 0x1400) || (vf & 0x4816) || u->mode == 10 || u->mode == 11) continue;
                    float dx = u->s.x - pg.x, dz = u->s.z - pg.z;
                    /* side 1 (0x10042b07): its stealth over the player's sensors by k shows it only within
                     * {750, 500, 300, 150}[k - 1] x 100 of 3D distance (0x100b0d4b, 0x10088182) */
                    if (u->side == 1) {
                        static const int seen[5] = {0, 750, 500, 300, 150};
                        int k = u->cb.gr.stealth - pcp->gr.sensors;
                        if (k > 4) k = 4;
                        float dy = u->s.y - pg.y, d = SDL_sqrtf(dx * dx + dy * dy + dz * dz);
                        if (k >= 1 && d / 100.0f > (float)seen[k]) continue;
                    }
                    if (i == tgt) hs.tgt_contact = hs.ncontacts;
                    hs.contact[hs.ncontacts].x = dx * c - dz * sn;
                    hs.contact[hs.ncontacts].z = dx * sn + dz * c;
                    hs.contact[hs.ncontacts].kind = u->side >= 0 && u->side <= 2 ? u->side : HUD_RADAR_NEUTRAL;
                    hs.ncontacts++;
                }
                /* structures: the object table's +0 & 0x1400 (GT +0x14) and none of 0x1e (destroyed), at their
                 * object's place, by their AFFL team's side (none: 2; 0x10042b22) */
                for (int i = 0; i < msn->ntgt && i < sts.n && hs.ncontacts < HUD_MAX_CONTACTS; i++) {
                    if (rdr.mode == 4 && i != stgt) continue;
                    const mission_target *g = &msn->tgt[i];
                    if (!(g->gflags & 0x1400) || (g->gflags & 0x1e) || sts.s[i].dead || g->obj < 0) continue;
                    float dx = msn->obj[g->obj].x - pg.x, dz = msn->obj[g->obj].z - pg.z;
                    int sd = g->team < 0 || g->team >= 64 ? 2 : msn->team_side[g->team];
                    if (i == stgt) hs.tgt_contact = hs.ncontacts;
                    hs.contact[hs.ncontacts].x = dx * c - dz * sn;
                    hs.contact[hs.ncontacts].z = dx * sn + dz * c;
                    hs.contact[hs.ncontacts].kind = sd >= 0 && sd <= 2 ? sd : HUD_RADAR_NEUTRAL;
                    hs.ncontacts++;
                }
            }
            if (message_visible) hs.msg = hud_msg;
            if (spectator_hint) hs.spectator_hint = mp_death_prompt(mpg);
            char chat_prompt[sizeof hud_msg];
            if (typing) {
                if (chat_to < 0) snprintf(chat_prompt, sizeof chat_prompt, "To all: %s_", chat);
                else snprintf(chat_prompt, sizeof chat_prompt, "To %.16s: %s_", mp_name(mpg, chat_to), chat);
                hs.msg = chat_prompt;
            }
            /* the radar's mode and range, the HUD's state (src/radar.h); on the map the contacts at their projections */
            hs.radar_mode = spectating ? 0 : rdr.mode;
            hs.radar_range = (float)radar_range(&rdr);
            if (!sim_paused && started == 2 && (pcp->gr.pilot & PILOT_BIT(PILOT_AUTO_TARGET))) {
                bool enemy = false;
                const float radius = hs.radar_range * 0.5f;
                for (int i = 0; i < hs.ncontacts && !enemy; i++) {
                    float x = hs.contact[i].x, z = hs.contact[i].z;
                    enemy = hs.contact[i].kind == HUD_RADAR_ENEMY && x * x + z * z <= radius * radius;
                }
                if (enemy && !auto_target_seen) {
                    int next = nearest_enemy(&us, pi, stgt >= 0 ? STRUCT_ID + stgt : tgt);
                    if (next >= STRUCT_ID) { stgt = next - STRUCT_ID; tgt = -1; }
                    else { tgt = next; stgt = -1; }
                }
                auto_target_seen = enemy;
            }
            hs.hud_off = spectating || !show_hud || rdr.hud == 0;
            hs.paused = paused;
            hs.warn = !spectating && rdr.msg_until > (int)sim_ticks ? "SATELLITE UPLINK NOT FUNCTIONING" : NULL;
            if (!hs.warn && !hs.hud_off && !menu && !paused && !free_cam && rdr.mode != 4 &&
                tgt == bt.deflected_target && us.ticks < bt.deflected_until)
                hs.warn = "SHOT DEFLECTED";
            if (rdr.mode == 4) {
                for (int i = 0; i < hs.ncontacts; i++) {
                    float px, py;
                    if (!world_map_project(video.hud_width, SIM_HEIGHT, hs.radar_range,
                                           hs.contact[i].x, hs.contact[i].z, &px, &py)) px = py = -1000;
                    hs.contact[i].x = px; hs.contact[i].z = py;
                }
            }
            sim_hud_clear(&video);
            hud_draw(hd, video.hud_pixels, video.width, video.height, video.hud_width, video.height >= 1080,
                     world_palette(w), &hs, sim_hud_tiled(&video) ? &video.dirty_hud : NULL);
        }
        /* HG_SHOT=<file.ppm>:<frame> writes that frame (a test aid) */
        const char *shot = getenv("HG_SHOT");
        const char *separator = shot ? strrchr(shot, ':') : NULL;
        bool taking_shot = separator && frame == atoi(separator + 1);
        if (keys.rumble && input_focused) {
            if (!was_paused && sim_paused) {
                controller_rumble(&controller, 0, 0, 0);
                feedback_until = 0;
            } else if (!sim_paused && !menu) {
                if (taken_before != mission_stats.taken) {
                    controller_rumble(&controller, 36000, 42000, 190);
                    feedback_until = (unsigned)sim_ticks + 38;
                } else if ((unsigned)sim_ticks >= feedback_until && bumped_frame) {
                    controller_rumble(&controller, 28000, 4000, 125);
                    feedback_until = (unsigned)sim_ticks + 25;
                } else if ((unsigned)sim_ticks >= feedback_until && shots_before != mission_stats.shots) {
                    controller_rumble(&controller, 6000, 23000, 50);
                    feedback_until = (unsigned)sim_ticks + 10;
                }
            }
        }
        frame++;
        int level = escmenu_level(ev.bright);
        if (gamma_level != level) {
            escmenu_gamma(level, 0, gamma[0]);
            escmenu_gamma(level, 1, gamma[1]);
            gamma_level = level;
        }
        SDL_Texture *scene_texture = video.texture;
        SDL_Texture *mfd_texture = inset.texture;
        const uint8_t *lut = sw || level != 8 ? gamma[!!sw] : NULL;
        uint32_t *mfd_pixels = mfd_rect.w > 0 && !video.gpu ?
                               (inset.resolved ? inset.resolved : inset.scene.color) : NULL;
        if (video.gpu) {
            /* Resolve supersampling at the scene size before scaling it to the display. */
            const uint8_t *gpu_lut = lut ? lut : gamma[0];
            if (lut || rt->sample_scale > 1) {
                scene_texture = raster_gpu_tone(video.gpu, &video.gpu_view, video.scene_w, video.scene_h, gpu_lut);
                if (!scene_texture) {
                    fprintf(stderr, "Could not resolve the GPU scene: %s\n", SDL_GetError());
                    mission_error = 1;
                    break;
                }
                SDL_SetTextureScaleMode(scene_texture, video.scene_h == video.height ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_LINEAR);
            }
            if (mfd_rect.w > 0 && (lut || inset.scene.sample_scale > 1)) {
                mfd_texture = raster_gpu_tone(video.gpu, &inset.view, inset.width, inset.height, gpu_lut);
                if (!mfd_texture) {
                    fprintf(stderr, "Could not resolve the GPU cockpit display: %s\n", SDL_GetError());
                    mission_error = 1;
                    break;
                }
            }
        } else if (lut) {
            sim_gamma(pixels, (size_t)video.scene_w * video.scene_h, lut);
            if (mfd_pixels) sim_gamma(mfd_pixels, (size_t)inset.width * inset.height, lut);
        }
        if (pixels) SDL_UpdateTexture(video.texture, NULL, pixels, video.scene_w * 4);
        SDL_RenderClear(ren);
        SDL_RenderTexture(ren, scene_texture, NULL, NULL);
        if (mfd_rect.w > 0) {
            if (mfd_pixels) SDL_UpdateTexture(mfd_texture, NULL, mfd_pixels, inset.width * 4);
            SDL_RenderTexture(ren, mfd_texture, NULL, &mfd_rect);
        }
        if (hud_visible && !sim_hud_draw(ren, &video, lut)) {
            fprintf(stderr, "Could not draw the mission HUD: %s\n", SDL_GetError());
            mission_error = 1;
            break;
        }
        if (taking_shot) {
            char path[512];
            snprintf(path, sizeof path, "%.*s", (int)(separator - shot), shot);
            sim_frame_shot(ren, &video, scene_texture, pixels, hud_visible, mfd_texture, &inset, mfd_rect, path);
        }
        Uint64 render_end = SDL_GetTicksNS();
        SDL_RenderPresent(ren);
        if (!sim_paused && !display_scene_scale(*display) && video.height >= 1080 && !taking_shot) {
            if (!(*display & DISPLAY_VSYNC)) render_end = SDL_GetTicksNS();
            double ms = (render_end - render_begin) / 1000000.0;
            render_ms = render_ms ? (7.0 * render_ms + ms) / 8.0 : ms;
            if (!adapt_at) adapt_at = now + 350;
            if (now >= adapt_at) {
                int current = video.scene_h;
                adaptive_height = render_ms > 24.0 ? SDL_max(480, current * 4 / 5) :
                                  render_ms < 12.0 ? SDL_min(video.height, current * 5 / 4) : current;
                adapt_at = now + (adaptive_height < current ? 350 : 1500);
            }
        } else {
            render_ms = 0;
            adapt_at = 0;
        }
        if (sim_paused) SDL_Delay(10);
    }
    /* the objectives for the debriefing (0x1006977c: the player's group's shown ones, done and order byte) */
    stat_result.n = 0;
    stat_result.kills = mission_stats.kills;
    stat_result.crit_zones = pcp->crit_zones;
    stat_result.crit_hits = pcp->crit_hits;
    stat_result.cockpit_hit = pcp->cockpit_hit;
    stat_result.design_stealth = g.stealth;
    stat_result.shots = mission_stats.shots;
    stat_result.hits = mission_stats.hits;
    stat_result.hits_taken = mission_stats.taken;
    stat_result.fire_at_player = us.fire_at_player;
    stat_result.valid = 1;
    for (int k = 0; has_mtbl && k < world_mission(w)->mtbl[objective_group].nobj && stat_result.n < DEBRIEF_MAX; k++) {
        const mission_objective *ob = &world_mission(w)->mtbl[objective_group].obj[k];
        if (!obj.st[objective_group][k].visible) continue;
        debrief_obj *d = &stat_result.o[stat_result.n++];
        snprintf(d->text, sizeof d->text, "%.63s", ob->text);
        d->done = obj.st[objective_group][k].state == OBJ_DONE;
        d->order = ob->order;
    }
    stat_objectives[0] = 0;
    if (has_mtbl)
        for (int k = 0; k < world_mission(w)->mtbl[objective_group].nobj; k++) {
            const mission_objective *ob = &world_mission(w)->mtbl[objective_group].obj[k];
            unsigned ty = objectives_type(&obj, objective_group, k);
            if (!obj.st[objective_group][k].visible || !ob->order || !ob->text[0] || (ty >= 0x8000 && ty <= 0x8002)) continue;
            size_t L = strlen(stat_objectives);
            snprintf(stat_objectives + L, sizeof stat_objectives - L, "%s%s%s\n",
                     ob->order == 1 ? "Primary: " : ob->order == 8 ? "Return: " : "Secondary: ", ob->text,
                     obj.st[objective_group][k].state == OBJ_DONE ? " - Complete" : obj.st[objective_group][k].state == OBJ_FAILED ? " - InComplete" : "");
        }
    if (mpg) {   /* the scores (0x10035105) */
        mp_end(mpg);
        mp_outcome = outcome;
        mission_stats.kills = mp_enemy_kills(mpg, mp_slot(mpg), mission_stats.kills);
        mp_results[0] = 0;
        for (int k = 0; k < mp_count(mpg); k++) {
            printf("mp score %d %s %d\n", k, mp_name(mpg, k), mp_score(mpg, k));
            size_t l = strlen(mp_results);
            snprintf(mp_results + l, sizeof mp_results - l, "%s\t%d\n", mp_name(mpg, k), mp_score(mpg, k));
        }
        fflush(stdout);
        mp_close(mpg);
        mpg = NULL;
    }
release_mission:
    if (chat_to >= -1) SDL_StopTextInput(win);
    if (relative_mouse) SDL_SetWindowRelativeMouseMode(win, false);
    if (cursor_hidden) SDL_ShowCursor();
    if (keys.rumble) controller_rumble(&controller, 0, 0, 0);
    controller_close(&controller);
    if (mpg) {
        mp_close(mpg);
        mpg = NULL;
    }
    audio_music_stop();
    audio_stop(vo.voice);
    vo.voice = 0;
    wave_free(&vo.wave);
    sfx_free();
    if (audio_paused) audio_set_paused(0);
    sim_mfd_free(&inset, video.gpu);
    ob_radio = NULL;
    sim_frame_free(&video);
    raster_gpu_destroy(video.gpu);
    SDL_SetRenderLogicalPresentation(ren, SIM_WIDTH, SIM_HEIGHT, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    display_confine_pointer(SDL_GetRenderWindow(ren));
    particles_free(parts);
    parts = NULL;
    hud_free(hd);
    objectives_free(&obj);
    world_free(w);
    tgt_w = NULL;
    tgt_msn = NULL;
    tgt_sts = NULL;
    fx_battle = NULL;
    g_sim_ticks = NULL;
    if (memcmp(&sc, &opts.snd, sizeof sc)) {
        hg_sndcfg current;
        audio_cfg_load(game, &current);
        for (size_t i = 0; i < sizeof sc.v / sizeof *sc.v; i++)
            if (sc.v[i] != opts.snd.v[i]) current.v[i] = sc.v[i];
        if (audio_cfg_save(game, &current)) fprintf(stderr, "Could not save hgsnd.cfg in %s\n", game);
    }
    if (keys.autocenter >= 0 && keys.autocenter != evc.joycenter) {
        hg_keymap current;
        keymap_load(&current, game);
        current.autocenter = evc.joycenter;
        if (keymap_save(&current, game)) fprintf(stderr, "Could not save hgcontrols.cfg in %s\n", game);
    }
    return mission_error ? MISSION_ERROR : quit || fled ? MISSION_EXIT : result;
}

#ifdef _WIN32
static SDL_Renderer *windows_gpu_renderer(SDL_Window *window, unsigned display)
{
    /* Keep Vulkan as the default for existing installations. */
    const char *preferred = display_gpu_driver(display);
    const char *first = preferred ? preferred : "vulkan";
    const char *drivers[] = {first, !strcmp(first, "vulkan") ? "direct3d12" : "vulkan"};
    for (size_t i = 0; i < SDL_arraysize(drivers); i++) {
        SDL_Renderer *renderer = raster_gpu_renderer(window, drivers[i]);
        if (renderer) {
            /* Verify the mission pipelines before committing to the renderer. */
            raster_gpu *probe = raster_gpu_create(renderer);
            if (probe) {
                raster_gpu_destroy(probe);
                return renderer;
            }
        }
        fprintf(stderr, "Could not initialize %s for 3D rendering: %s\n", drivers[i], SDL_GetError());
        if (renderer) SDL_DestroyRenderer(renderer);
    }
    return NULL;
}
#endif

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--help")) {
        printf("usage: heavygear [<game folder>|--choose-folder] [-w] [--aspect=auto|4:3] [--hud=wide|original]\n"
                "                 [--aa=0|4] [--vsync=0|1] [--resolution=480|720|960|1080|1440|2160|native]\n"
                "                 [--videos=original|smooth|scanlines|crt|crt_curved]\n"
                "                 [--render-scale=auto|100|75|50]\n"
#ifdef _WIN32
                "                 [--gpu=auto|vulkan|dx12]\n"
#endif
                "                 [--rudder-axis=N] [--throttle-axis=N]\n");
        return 0;
    }
    const char *script = getenv("HG_SCRIPT");
    bool choose = argc >= 2 && !strcmp(argv[1], "--choose-folder");
    bool explicit_folder = argc >= 2 && argv[1][0] != '-';
    bool needs_folder = !explicit_folder;
    char *selected = NULL;
    if (needs_folder) {
        if (script) { fprintf(stderr, "HG_SCRIPT requires a game folder.\n"); return 2; }
        if (!SDL_Init(SDL_INIT_VIDEO)) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
        int picked = gamefolder_select(&selected, choose);
        if (picked) { SDL_Quit(); return picked < 0 ? 1 : 0; }
    }
    const char *game = needs_folder ? selected : argv[1];
    unsigned display = display_load(game);
    int windowed = getenv("HG_WINDOWED") && strcmp(getenv("HG_WINDOWED"), "0");
    for (int i = explicit_folder || choose ? 2 : 1; i < argc; i++) {
        if (!strcmp(argv[i], "-w") || !strcmp(argv[i], "--windowed")) {
            windowed = 1;
        } else if (strncmp(argv[i], "--", 2) ||
                   (display_option(&display, argv[i] + 2) && controller_option(&stick_layout, argv[i] + 2))) {
            fprintf(stderr, "Unknown option %s\n", argv[i]);
            SDL_free(selected);
            if (needs_folder) SDL_Quit();
            return 2;
        }
    }
    char err[256];
    hg_archive *a = hga_open(game, err, sizeof err);
    if (!a) {
        fprintf(stderr, "%s\n", err);
        if (needs_folder) {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Heavy Gear", err, NULL);
            SDL_Quit();
        }
        SDL_free(selected);
        return 1;
    }
    if (!hga_has_patch(a)) {
        const char *base = SDL_GetBasePath();
        char p[1200];
        snprintf(p, sizeof p, "%sgamedata/patch12/Patch", base ? base : "");
        if (hga_set_patch_fallback(a, p)) hga_set_patch_fallback(a, "gamedata/patch12/Patch");
    }
    const char *mission_override = getenv("HG_MISSION");
    front *fe = NULL;
    SDL_Window *win = NULL;
    SDL_Renderer *ren = NULL;
    SDL_Texture *tx = NULL;
    int exit_code = 0;
    if (!script) {
        if (!needs_folder && !SDL_Init(SDL_INIT_VIDEO)) {
            fprintf(stderr, "SDL: %s\n", SDL_GetError());
            hga_close(a);
            return 1;
        }
        SDL_InitSubSystem(SDL_INIT_GAMEPAD);
        if (audio_open()) fprintf(stderr, "no sound: %s\n", SDL_GetError());
    }
    if (script || !mission_override) {
        fe = front_open(a, game, &display);
        if (!fe) {
            fprintf(stderr, "Could not initialize the front end.\n");
            exit_code = 1;
            goto done;
        }
    }
    static uint32_t frame[SIM_WIDTH * SIM_HEIGHT];
    if (script) {
        char buf[4096];
        snprintf(buf, sizeof buf, "%s", script);
        for (char *step = strtok(buf, ";"); step; step = strtok(NULL, ";")) {
            while (*step == ' ') step++;
            int x, y;
            if (step[0] == 'c' && sscanf(step + 1, "%d %d", &x, &y) == 2) {
                front_mouse(fe, x, y, 0); front_mouse(fe, x, y, 1); front_mouse(fe, x, y, 0);
            } else if (step[0] == 'm' && sscanf(step + 1, "%d %d", &x, &y) == 2) front_mouse(fe, x, y, 0);
            else if (step[0] == 'd' && sscanf(step + 1, "%d %d", &x, &y) == 2) front_mouse(fe, x, y, 1);
            else if (step[0] == 't') for (const char *c = step + 2; *c; c++) front_char(fe, (unsigned char)*c);
            else if (step[0] == 'k') front_key(fe, (int)strtol(step + 1, NULL, 0));
            else if (step[0] == 'q' && sscanf(step + 1, "%d %d", &x, &y) == 2)
                front_controls_key(fe, x, y, false);
            else if (step[0] == 'K' && sscanf(step + 1, "%d %d", &x, &y) == 2) front_keys(fe, x, y);
            else if (step[0] == 'S') front_state(fe, (int)strtol(step + 1, NULL, 0));
            else if (step[0] == 'W') front_mission_over(fe, atoi(step + 1));
            else if (step[0] == 'Y') {   /* testing: a sample result for the debriefing's score (before W) */
                static const debrief_in t = {.n = 3, .o = {{"Destroy all Enemies", 1, 1}, {"Destroy Base at Way ECHO", 1, 1},
                                                         {"Defend Your Unit", 0, 2}}, .kills = 3, .valid = 1};
                front_mission_result(fe, &t);
            }
            else if (step[0] == 'X') { front_mission_stats(fe, "Vehicle Kills: 3\nHit Rate: 42%\nHits Taken: 17\nSquad-mate Kills: 1\nSquad-mates Killed: 0"); front_mission_objectives(fe, "Primary: Destroy all Enemies - Complete\nPrimary: Destroy Base at Way ECHO - Complete\nPrimary: Defend Your Unit\n"); }
            else if (step[0] == 's') { front_draw(fe, frame); write_ppm(step + 2, frame, 640, 480); }
            else if (step[0] == 'z') {   /* n ms of real time, the front end ticking (the multiplayer screens' network) */
                for (long n = strtol(step + 1, NULL, 0); n > 0; n -= 10) { SDL_Delay(10); front_tick(fe, SDL_GetTicks()); }
            }
            else if (step[0] == 'w') {
                /* let n ms of the front end's time pass (animations, narration) */
                static uint64_t clk = 1000;
                for (long n = strtol(step + 1, NULL, 0); n > 0; n -= 10) front_tick(fe, clk += 10);
            }
            int r = front_poll(fe);
            if (r == FRONT_MOVIE) printf("movie %s\n", front_movie(fe));
            if (r == FRONT_LAUNCH) printf("launch %s\n", front_scenario(fe));
            if (r == FRONT_QUIT) printf("quit\n");
            printf("%s: %s\n", step, front_screen(fe));
        }
        goto done;
    }
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (!windowed) flags |= SDL_WINDOW_FULLSCREEN;
    win = SDL_CreateWindow("Heavy Gear", 1280, 960, flags);
    const char *driver = SDL_GetHint(SDL_HINT_RENDER_DRIVER);
    if (win && (!driver || !strcmp(driver, "gpu"))) {
#ifdef _WIN32
        if (!SDL_GetHint(SDL_HINT_GPU_DRIVER))
            ren = windows_gpu_renderer(win, display);
        else
#endif
            ren = raster_gpu_renderer(win, NULL);
        if (!ren) fprintf(stderr, "SDL GPU renderer unavailable: %s\n", SDL_GetError());
    }
    if (win && !ren && (!driver || strcmp(driver, "gpu"))) {
#ifdef _WIN32
        ren = SDL_CreateRenderer(win, driver ? driver : "software");
#else
        ren = SDL_CreateRenderer(win, driver);
#endif
    }
    if (!win || !ren) {
        fprintf(stderr, "Could not create the game window: %s\n", SDL_GetError());
        exit_code = 1;
        goto done;
    }
    if (fe) front_renderer(fe, ren);
    SDL_SetCursor(SDL_GetDefaultCursor());
    if (!strcmp(SDL_GetRendererName(ren), "gpu")) {
        SDL_GPUDevice *device = SDL_GetGPURendererDevice(ren);
        fprintf(stderr, "3D renderer: %s (%s)\n", SDL_GetGPUDeviceDriver(device),
                SDL_GetStringProperty(SDL_GetGPUDeviceProperties(device), SDL_PROP_GPU_DEVICE_NAME_STRING, "unknown GPU"));
    } else fprintf(stderr, "3D renderer: CPU fallback (%s presentation)\n", SDL_GetRendererName(ren));
#ifndef __APPLE__
    const char *base = SDL_GetBasePath();
    char icon_path[1200];
    snprintf(icon_path, sizeof icon_path, "%sassets/heavygear.bmp", base ? base : "");
    SDL_Surface *icon = SDL_LoadBMP(icon_path);
    if (icon) {
        SDL_SetWindowIcon(win, icon);
        SDL_DestroySurface(icon);
    }
#endif
    if ((display & DISPLAY_VSYNC) && !SDL_SetRenderVSync(ren, 1)) {
        fprintf(stderr, "Could not enable VSync: %s\n", SDL_GetError());
        display &= ~DISPLAY_VSYNC;
    }
    SDL_SetRenderLogicalPresentation(ren, SIM_WIDTH, SIM_HEIGHT, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    display_confine_pointer(win);
    /* HG_MOVIE=<name> (e.g. ZL_CUT01) plays that cutscene first, for testing */
    const char *movie_override = getenv("HG_MOVIE");
    if (movie_override) {
        int ret = movie_play(ren, game, movie_override, display_video_filter(display));
        printf("movie %s: %d\n", movie_override, ret);
        if (ret == 1) goto done;
    }
    /* HG_MISSION=<scene record> (e.g. m01_scn1) goes straight into that mission, for testing */
    if (mission_override) {
        /* the wingmen the mission's BRF (mXX_brf1) offers, every pilot alive */
        squad sq;
        int alive[10] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, mask = 0;
        {
            char bn[16];
            snprintf(bn, sizeof bn, "%.3s_brf1", mission_override);
            size_t bl;
            uint8_t *bd = hga_load(a, bn, "BRF", &bl, NULL);
            static hg_brf hb;
            if (bd && !brf_parse(bd, bl, &hb)) mask = hb.squad;
            free(bd);
        }
        squad_default(&sq, mask, alive, 1);
        for (int i = 0; i < 2; i++) snprintf(sq.gear[i], sizeof sq.gear[i], "%s", sq.pilot[i] >= 0 ? "gacheeta" : "");   /* the gear list's first at tech 0 */
        if (getenv("HG_NET_HOST") || getenv("HG_NET_JOIN")) {
            /* the session (the port's lobby: no screens): the host waits for HG_NET_PLAYERS (2) then starts */
            char nerr[128];
            const char *nm = getenv("HG_NET_NAME") ? getenv("HG_NET_NAME") : "Player";
            if (getenv("HG_NET_HOST")) netg = net_host(atoi(getenv("HG_NET_HOST")), nm, nerr, sizeof nerr);
            else {
                char h[128];
                snprintf(h, sizeof h, "%s", getenv("HG_NET_JOIN"));
                char *c = strrchr(h, ':');
                int port = 0;
                if (c) { *c = 0; port = atoi(c + 1); }
                netg = net_join(h, port, nm, nerr, sizeof nerr);
            }
            if (!netg) { fprintf(stderr, "net: %s\n", nerr); exit_code = 1; goto done; }
            int want = getenv("HG_NET_PLAYERS") ? atoi(getenv("HG_NET_PLAYERS")) : 2;
            Uint64 t0 = SDL_GetTicks();
            while (!net_started(netg) && SDL_GetTicks() - t0 < 60000) {
                net_poll(netg);
                if (net_is_host(netg) && net_players(netg, NULL) >= want) net_start(netg, 0);
                SDL_Delay(10);
            }
            if (net_started(netg) <= 0) { fprintf(stderr, "net: no session\n"); exit_code = 1; goto done; }
            fprintf(stderr, "net: player %d of %d\n", net_me(netg), net_players(netg, NULL));
        }
        int res = run_mission(ren, &display, a, game, mission_override, netg ? NULL : &sq, getenv("HG_GEAR"), (unsigned)-1, NULL, 0);
        exit_code = res == MISSION_ERROR ? 1 : 0;
        goto done;
    }
    tx = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, SIM_WIDTH, SIM_HEIGHT);
    if (!tx || !SDL_SetTextureScaleMode(tx, SDL_SCALEMODE_NEAREST)) {
        fprintf(stderr, "Could not create the front end framebuffer: %s\n", SDL_GetError());
        exit_code = 1;
        goto done;
    }
    SDL_StartTextInput(win);
    int down = 0;
    for (int run = 1; run;) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (display_handle_event(win, &e)) continue;
            if (e.type == SDL_EVENT_QUIT) run = 0;
            if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
                down = 0;
                front_cancel_mouse(fe);
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                SDL_ConvertEventToRenderCoordinates(ren, &e);
                float fx = e.type == SDL_EVENT_MOUSE_MOTION ? e.motion.x : e.button.x;
                float fy = e.type == SDL_EVENT_MOUSE_MOTION ? e.motion.y : e.button.y;
                if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT) down = 1;
                if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT) down = 0;
                front_mouse(fe, (int)fx, (int)fy, down);
            }
            if (e.type == SDL_EVENT_TEXT_INPUT)
                for (const unsigned char *c = (const unsigned char *)e.text.text; *c; c++) if (*c < 0x80) front_char(fe, *c);
            if (e.type == SDL_EVENT_KEY_DOWN) {
                if (front_controls_key(fe, e.key.scancode, e.key.mod, e.key.repeat)) continue;
                switch (e.key.key) {
                case SDLK_BACKSPACE: front_key(fe, SHELL_KEY_BACKSPACE); break;
                case SDLK_ESCAPE: if (!e.key.repeat) front_key(fe, 0x1b); break;
                case SDLK_LEFT: front_key(fe, SHELL_KEY_LEFT); break;
                case SDLK_RIGHT: front_key(fe, SHELL_KEY_RIGHT); break;
                case SDLK_UP: front_key(fe, SHELL_KEY_UP); break;
                case SDLK_DOWN: front_key(fe, SHELL_KEY_DOWN); break;
                case SDLK_KP_2: front_key(fe, SHELL_KEY_PAD2); break;
                case SDLK_KP_4: front_key(fe, SHELL_KEY_PAD4); break;
                case SDLK_KP_6: front_key(fe, SHELL_KEY_PAD6); break;
                case SDLK_KP_8: front_key(fe, SHELL_KEY_PAD8); break;
                case SDLK_KP_PLUS: front_key(fe, SHELL_KEY_PAD_PLUS); break;
                case SDLK_KP_MINUS: front_key(fe, SHELL_KEY_PAD_MINUS); break;
                case SDLK_DELETE: front_key(fe, SHELL_KEY_DELETE); break;
                case SDLK_RETURN: if (!(e.key.mod & SDL_KMOD_ALT)) front_key(fe, 0x0d); break;
                }
            }
        }
        {
            const bool *ks = SDL_GetKeyboardState(NULL);
            front_keys(fe, ks[SDL_SCANCODE_LEFT], ks[SDL_SCANCODE_RIGHT]);
        }
        front_tick(fe, SDL_GetTicks());
        int r = front_poll(fe);
        if (r == FRONT_QUIT) run = 0;
        if (r == FRONT_MOVIE || r == FRONT_LAUNCH) {
            down = 0;
            front_cancel_mouse(fe);
            front_sound_pause(fe);
        }
        if (r == FRONT_MOVIE) {
            if (movie_play(ren, game, front_movie(fe), display_video_filter(display)) == 1) run = 0;
        }
        if (r == FRONT_LAUNCH) {
            char scn[16];
            snprintf(scn, sizeof scn, "%s", front_scenario(fe));
            for (char *c = scn; *c; c++) *c = (char)tolower((unsigned char)*c);
            SDL_StopTextInput(win);
            net *fn = front_net(fe);   /* a multiplayer game (src/mpscreens.h): the sim takes the session over */
            if (fn) netg = fn;
            int res = run_mission(ren, &display, a, game, scn, fn ? NULL : front_squad(fe),
                                  fn ? NULL : front_player_gear(fe), front_pilot_abilities(fe), front_mp_gears(fe), front_mp_rules(fe));
            SDL_StartTextInput(win);
            if (fn) netg = NULL;   /* the front end still owns the LAN session */
            if (res == MISSION_ERROR) { exit_code = 1; break; }
            if (res == MISSION_EXIT) { run = 0; continue; }
            int hit_rate = mission_stats.shots ? SDL_min(100, (int)((long long)mission_stats.hits * 100 / mission_stats.shots)) : 0;
            char st[256];
            if (fn) {
                snprintf(st, sizeof st, "Vehicle Kills: %d\nHit Rate: %d%%\nHits Taken: %d\nDeaths: %d",
                         mission_stats.kills, hit_rate, mission_stats.taken, stat_result.deaths);
                front_mp_over(fe, mp_outcome, mp_results, stat_objectives, st);
            } else {
                front_squad_lost(fe, stat_slot_lost[1], stat_slot_lost[2]);
                front_mission_result(fe, &stat_result);
                front_mission_over(fe, res);
                snprintf(st, sizeof st, "Vehicle Kills: %d\nHit Rate: %d%%\nHits Taken: %d\nSquad-mate Kills: %d\nSquad-mates Killed: %d",
                         mission_stats.kills, hit_rate, mission_stats.taken, mission_stats.mate_kills, stat_mates_lost);
                front_mission_stats(fe, st);
                front_mission_objectives(fe, stat_objectives);
            }
        }
        front_draw(fe, frame);
        SDL_UpdateTexture(tx, NULL, frame, 640 * 4);
        SDL_RenderClear(ren);
        SDL_RenderTexture(ren, tx, NULL, NULL);
        SDL_RenderPresent(ren);
        SDL_Delay(10);
    }
done:
    if (netg) net_close(netg);
    front_close(fe);
    if (!script) {
        if (tx) SDL_DestroyTexture(tx);
        if (ren) SDL_DestroyRenderer(ren);
        if (win) SDL_DestroyWindow(win);
        audio_close();
        SDL_Quit();
    }
    hga_close(a);
    SDL_free(selected);
    return exit_code;
}
