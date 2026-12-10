/*
 * test_objectives - the objective rules (HGSIM 0x100684db / 0x1006932f) on a made-up table shaped like mission 1's:
 * a start objective, "destroy" and "defend" mandatory ones, a "complete objective 2" action gated on the destroy,
 * and a "lose" action gated on the defence failing.
 */
#include "../src/objectives.h"

#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static int dead[4];
static int player_dead;
static int leader_missing;
static float leader_x;
static int structure_seen, structure_hit_group;
static int vdead_p(void *c, int g) { (void)c; return g < 0 ? player_dead : g < 4 ? dead[g] : 0; }
static int sdead(void *c, int t) { (void)c; (void)t; return 0; }
static int lead(void *c, int g, float *x, float *y, float *z, int *f)
{
    (void)c; (void)g;
    *x = leader_x; *y = *z = 0; *f = 0;
    return !leader_missing;
}

static int contact_seen(void *ctx, int kind, int index, int group)
{
    (void)ctx;
    return kind == OBJT_STRUCTURE && index == 150 && group == 8 && structure_seen;
}

static int hit_by(void *ctx, int kind, int index, int group)
{
    (void)ctx;
    if (kind != OBJT_STRUCTURE || index != 150 || group != structure_hit_group) return 0;
    structure_hit_group = -1;
    return 1;
}

static mission_objective ob[5];
static mission m;

static void setup(void)
{
    memset(&m, 0, sizeof m);
    memset(ob, 0, sizeof ob);
    m.mtbl[0].present = 1;
    m.mtbl[0].limit = -1;
    m.mtbl[0].nobj = 5;
    m.mtbl[0].obj = ob;
    for (int k = 0; k < 5; k++) { ob[k].limit = -1; ob[k].arg_group = ob[k].arg_obj = -1; }
    ob[0].type = 0x10; ob[0].must = 1;
    ob[1].type = 2; ob[1].must = 1; ob[1].ncond = 1; ob[1].cond[0].kind = 1; strcpy(ob[1].tag, "ENEMY");
    ob[2].type = 4; ob[2].must = 1; ob[2].ncond = 1; ob[2].cond[0].kind = 1; strcpy(ob[2].tag, "USERSTAR");
    ob[3].type = 0x100000; ob[3].ncond = 1; ob[3].cond[0].kind = 2; ob[3].cond[0].obj = 1; ob[3].arg_group = 0; ob[3].arg_obj = 2;
    ob[4].type = 0x20000; ob[4].ncond = 1; ob[4].cond[0].kind = 3; ob[4].cond[0].obj = 2; ob[4].arg_group = 0;
    static mission_gps gps[2];
    memset(gps, 0, sizeof gps);
    strcpy(gps[0].tag, "ENEMY"); gps[0].mask = 0x737; gps[0].group = 1;
    strcpy(gps[1].tag, "ENEMY"); gps[1].mask = 0x7; gps[1].group = 1;
    /* the order: the MTBL (0), the BTAG ENEMY's scope (1), the two GPS (2, 3); USERSTAR at the end */
    m.mtbl[0].seq = 0;
    gps[0].scope = gps[1].scope = 1; gps[0].seq = 2; gps[1].seq = 3;
    m.reg_seq = 4; m.user_seq = -1;
    m.gps = gps; m.ngps = 2;
}

int main(void)
{
    static objectives o;
    setup();
    obj_world w = {.vehicle_dead = vdead_p, .structure_dead = sdead, .leader = lead};
    if (objectives_init(&o, &m, -1, 0x4007, 0)) return 1;
    CHECK(o.st[0][1].ntgt == 2 && o.st[0][2].ntgt == 1, "targets %d %d", o.st[0][1].ntgt, o.st[0][2].ntgt);
    {   /* an MTBL loaded after the scope opened takes none of its targets (0x1006663a found it unloaded) */
        static objectives o2;
        m.mtbl[0].seq = 1;
        if (objectives_init(&o2, &m, -1, 0x4007, 0)) return 1;
        CHECK(o2.st[0][1].ntgt == 0 && o2.st[0][2].ntgt == 1, "late MTBL %d %d", o2.st[0][1].ntgt, o2.st[0][2].ntgt);
        objectives_free(&o2);
        m.mtbl[0].seq = 0;
    }
    int r = objectives_tick(&o, 181, &w, 0);
    CHECK(r == GROUP_RUNNING && o.st[0][0].state == OBJ_DONE && o.st[0][1].state == OBJ_PENDING, "start");
    dead[0] = 1;
    r = objectives_tick(&o, 362, &w, 0);
    CHECK(r == GROUP_RUNNING && o.st[0][1].state == OBJ_PENDING, "one of two destroyed");
    dead[1] = 1;
    r = objectives_tick(&o, 543, &w, 0);
    /* destroy done -> the action completes the defence -> every mandatory objective done -> won */
    CHECK(o.st[0][1].state == OBJ_DONE && o.st[0][2].state == OBJ_DONE && r == GROUP_WON, "won: %d %d %d",
          o.st[0][1].state, o.st[0][2].state, r);

    objectives_free(&o);
    setup();
    memset(dead, 0, sizeof dead);
    if (objectives_init(&o, &m, -1, 0x4007, 0)) return 1;
    objectives_tick(&o, 181, &w, 0);
    player_dead = 1;
    r = objectives_tick(&o, 362, &w, 0);
    CHECK(o.st[0][2].state == OBJ_FAILED && r == GROUP_LOST, "lost: %d %d", o.st[0][2].state, r);

    /* the mission channel (0x100096c3 / 0x10009d0e): a shown 0x8000 objective is its first message; sending it makes
     * it a 0x10000, which completes at its next step */
    objectives_free(&o);
    setup();
    player_dead = 0;
    memset(dead, 0, sizeof dead);
    ob[3].type = 0x8000; ob[3].visible = 1; ob[3].ncond = 1; ob[3].cond[0].kind = 2; ob[3].cond[0].obj = 0;
    ob[3].arg_group = -1;
    if (objectives_init(&o, &m, -1, 0x4007, 0)) return 1;
    objectives_tick(&o, 181, &w, 0);
    CHECK(objectives_radio_slot(&o, 0, 0) == 3 && objectives_radio_slot(&o, 0, 1) == -1, "radio slot");
    objectives_tick(&o, 362, &w, 0);
    CHECK(o.st[0][3].state == OBJ_PENDING, "radio objective waits");
    objectives_call(&o, 0, 3);
    objectives_tick(&o, 543, &w, 0);
    CHECK(o.st[0][3].state == OBJ_DONE && objectives_radio_slot(&o, 0, 0) == -1, "sent: %d", o.st[0][3].state);

    objectives_free(&o);

    /* Co-op uses the computer's authored GPS targets and replaces USERSTAR with the LAN pilots. */
    setup();
    memset(dead, 0, sizeof dead);
    strcpy(m.gps[0].tag, "COMPUT01");
    strcpy(m.gps[1].tag, "COMPUT01");
    strcpy(ob[1].tag, "COMPUT01");
    m.mtbl[0].nobj = 2;
    m.user_seq = m.reg_seq++;
    mission_objective eliminate_pilots = {.type = 2, .tag = "USERSTAR", .limit = -1, .must = 1};
    m.mtbl[1] = (mission_mtbl){.present = 1, .limit = -1, .nobj = 1, .obj = &eliminate_pilots};
    if (objectives_init(&o, &m, -1, 0, 0)) return 1;
    CHECK(o.st[0][1].ntgt == 2 && o.st[1][0].ntgt == 0, "co-op loads AI targets without a synthetic pilot");
    objectives_add_network_player(&o, 0, 2, 1);
    objectives_add_network_player(&o, 0, 3, 1);
    o.network_groups |= 1u << 1;
    CHECK(o.st[1][0].ntgt == 2, "co-op binds both LAN pilots to USERSTAR");
    dead[0] = dead[2] = 1;
    CHECK(objectives_tick(&o, 181, &w, 0) == GROUP_RUNNING && o.st[1][0].state == OBJ_PENDING,
          "one Gear on each team remains");
    dead[1] = 1;
    CHECK(objectives_tick(&o, 362, &w, 0) == GROUP_WON && o.st[1][0].state == OBJ_PENDING,
          "both computer Gears destroyed completes the pilots' mission");
    objectives_free(&o);

    /* A condition referencing a mandatory objective beyond the old 64-entry limit. */
    static mission_objective large[66];
    memset(&m, 0, sizeof m);
    m.mtbl[0] = (mission_mtbl){.present = 1, .limit = -1, .nobj = 66, .obj = large};
    large[64] = (mission_objective){.type = 0x10, .must = 1, .limit = -1};
    large[65] = (mission_objective){.type = 0x10000, .arg_group = 0, .all = 1, .ncond = 1,
                                    .cond = {{.kind = 2, .obj = 64, .group = 0}}};
    if (objectives_init(&o, &m, -1, 0x4007, 0)) return 1;
    CHECK(objectives_tick(&o, 181, &w, 0) == GROUP_WON, "large table determines the group result");
    CHECK(o.st[0][64].state == OBJ_DONE && o.st[0][65].state == OBJ_DONE, "large table steps its last objectives");
    objectives_free(&o);

    /* Leaving a zone needs an actual leader outside it. */
    memset(&m, 0, sizeof m);
    mission_nav nav = {.tag = "ZONE", .radius = 1000, .mask = 0x2000, .seq = 1, .scope = 1};
    mission_objective leave = {.type = 0x2000, .tag = "ZONE", .limit = -1, .all = 1, .must = 1};
    m.nav = &nav;
    m.nnav = 1;
    m.reg_seq = 2;
    m.user_seq = -1;
    m.mtbl[0] = (mission_mtbl){.present = 1, .limit = -1, .nobj = 1, .obj = &leave};
    if (objectives_init(&o, &m, -1, 0x4007, 0)) return 1;
    leader_missing = 1;
    CHECK(objectives_tick(&o, 181, &w, 0) == GROUP_RUNNING, "missing leader cannot leave the zone");
    leader_missing = 0;
    CHECK(objectives_tick(&o, 362, &w, 0) == GROUP_RUNNING, "leader remains inside the zone");
    leader_x = 2000;
    CHECK(objectives_tick(&o, 543, &w, 0) == GROUP_WON, "leader outside completes the leave objective");
    objectives_free(&o);

    /* Mission 8's HQ is a structure with a full-byte target index and both reach and hit objectives. */
    memset(&m, 0, sizeof m);
    static mission_target target[151];
    target[150] = (mission_target){.tag = "HQ", .mask = 0x4008, .scope = 1, .seq = 2};
    mission_objective hq[] = {
        {.type = 8, .tag = "HQ", .limit = -1, .all = 1, .must = 1},
        {.type = 0x4000, .tag = "HQ", .limit = -1, .all = 1, .must = 1},
    };
    m.tgt = target;
    m.ntgt = 151;
    m.reg_seq = 3;
    m.user_seq = -1;
    m.mtbl[8] = (mission_mtbl){.present = 1, .limit = -1, .nobj = 2, .obj = hq};
    w.contact_seen = contact_seen;
    w.hit_by = hit_by;
    if (objectives_init(&o, &m, -1, 0x4007, 0)) return 1;
    structure_hit_group = 7;
    CHECK(objectives_tick(&o, 181, &w, 8) == GROUP_RUNNING, "an unvisited structure and wrong group hit remain open");
    structure_seen = 1;
    CHECK(objectives_tick(&o, 362, &w, 8) == GROUP_RUNNING && o.st[8][0].state == OBJ_DONE,
          "tracking the HQ completes its reach objective");
    structure_hit_group = 8;
    CHECK(objectives_tick(&o, 543, &w, 8) == GROUP_WON && structure_hit_group == -1,
          "the correct group's shot completes the hit objective");
    objectives_free(&o);

    if (fails) { printf("test_objectives: %d failures\n", fails); return 1; }
    printf("test_objectives: ok\n");
    return 0;
}
