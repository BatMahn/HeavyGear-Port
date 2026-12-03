#include "debrief.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the record's +0x138 + mission x 4 (0x101129bf / 0x101129d9): the in-memory record's +0x13c is the file's 128
 * bytes (FUN_10111ce0: param_1 + 0x4f), so mission m (1 .. 32) keeps its best kills at b13c[(m - 1) x 4] */
static int best_get(const career_char *c, int m)
{
    if (m < 1 || m > 32) return 0;
    int32_t v;
    memcpy(&v, c->b13c + (m - 1) * 4, 4);
    return v;
}

static void best_set(career_char *c, int m, int v)
{
    if (m < 1 || m > 32) return;
    int32_t x = v;
    memcpy(c->b13c + (m - 1) * 4, &x, 4);
}

/* 0x1011275d: medal counter i (the record's +0xac + i x 4) + 1; five of 2 make one of 3; five of 8 one of 9, four of 9
 * one of 10; 6 is a flag (1) */
void debrief_medal_count(career_char *c, int i)
{
    if (i < 0 || i >= 14) return;
    c->aac[i]++;
    switch (i) {
    case 2: if (c->aac[2] == 5) { c->aac[2] = 0; c->aac[3]++; } break;
    case 6: c->aac[6] = 1; break;
    case 8: if (c->aac[8] == 5) { c->aac[8] = 0; c->aac[9]++; } /* fall through */
    case 9: if (c->aac[9] == 4) { c->aac[9] = 0; c->aac[10]++; } break;
    }
}

const char *debrief_medal_name(int i)
{
    static const char *const names[] = {
        "Airborne Division Badge", "Prophet's Blessing", "Ebon Stone (Grave)", "Ebon Grave (Coffin)",
        "Northern Star", "Order of the Griffin", "Black Armband", "Ruby Tear", "Order of Charon (Black)",
        "Order of Charon (White)", "Order of Charon (Red)", "Crimson Sun", "Legion D'Honneur", "Service Ribbon"
    };
    return i >= 0 && i < 14 ? names[i] : "";
}

/* 0x100e042c: on a counted success, the faction's (0x10111766: 0 for types 1 / 4) counters by the kills */
static void medal_counts(career_char *c, int kills)
{
    int fac = c->type == 1 || c->type == 4 ? 0 : 1;
    if (fac == 1) {
        for (int i = 0; i < kills; i++) debrief_medal_count(c, 2);
        if (c->stat[11] == 6 || c->stat[11] == 8) debrief_medal_count(c, 0);
    } else {
        for (int i = 0; i < kills; i++) debrief_medal_count(c, 8);
        if (c->stat[7] == 0x12 && c->aac[6] == 0) debrief_medal_count(c, 6);
    }
}

/* 0x100e0679 and following. Each tier is checked highest first, so at most one tier advances per mission. */
static unsigned pilot_awards(career_char *c, const debrief_in *in)
{
    if (!in || !in->valid) return 0;
    const int32_t *earned = c->flag;
    const int avoided_fire = in->fire_at_player > 0 && in->hits_taken / in->fire_at_player == 0;
    const int accurate = in->shots > 0 && in->hits / in->shots > 0;
    unsigned awards = 0;
    if (!earned[PILOT_SPEED_3] && earned[PILOT_SPEED_2] && in->hits_taken == 0)
        awards |= PILOT_BIT(PILOT_SPEED_3);
    else if (!earned[PILOT_SPEED_2] && earned[PILOT_SPEED_1] && avoided_fire)
        awards |= PILOT_BIT(PILOT_SPEED_2);
    else if (!earned[PILOT_SPEED_1] && avoided_fire)
        awards |= PILOT_BIT(PILOT_SPEED_1);
    if (!earned[PILOT_SKATER] && in->skate_engagements >= 10 && rand() % 100 < 20)
        awards |= PILOT_BIT(PILOT_SKATER);
    if (!earned[PILOT_AUTO_TARGET] && rand() % 100 < 5)
        awards |= PILOT_BIT(PILOT_AUTO_TARGET);
    if (!earned[PILOT_MISSILE_WARNING] && in->missile_hits > 1)
        awards |= PILOT_BIT(PILOT_MISSILE_WARNING);
    if (accurate) {
        if (!earned[PILOT_RECOIL_3] && earned[PILOT_RECOIL_2]) awards |= PILOT_BIT(PILOT_RECOIL_3);
        else if (!earned[PILOT_RECOIL_2] && earned[PILOT_RECOIL_1]) awards |= PILOT_BIT(PILOT_RECOIL_2);
        else if (!earned[PILOT_RECOIL_1]) awards |= PILOT_BIT(PILOT_RECOIL_1);
    }
    if (!earned[PILOT_SENSORS] && in->elusive_contact && rand() % 100 < 20)
        awards |= PILOT_BIT(PILOT_SENSORS);
    if (!earned[PILOT_ECM] && c->stat[0x13] >= 3) awards |= PILOT_BIT(PILOT_ECM);
    if (!earned[PILOT_ARMOR_2] && earned[PILOT_ARMOR_1] && in->crit_zones > 0)
        awards |= PILOT_BIT(PILOT_ARMOR_2);
    else if (!earned[PILOT_ARMOR_1] && in->crit_hits > 20)
        awards |= PILOT_BIT(PILOT_ARMOR_1);
    if (!earned[PILOT_DAMAGE_CONTROL] && c->stat[0x12] >= 3) awards |= PILOT_BIT(PILOT_DAMAGE_CONTROL);
    if (!earned[PILOT_SECONDARY_SENSORS] && in->cockpit_hit && in->kills > 4)
        awards |= PILOT_BIT(PILOT_SECONDARY_SENSORS);
    for (int i = 0; i < PILOT_COUNT; i++)
        if (awards & PILOT_BIT(i)) c->flag[i] = 1;
    return awards;
}

/* HGSHELL 0x1010f690. The Tour caller supplies no strategic-objective bitsets and uses the 0.01 region step. */
static void tour_result(career_char *c, int north_won, const debrief_in *in)
{
    /* Intel, supply, reinforcements and victory by mission type (0x101af998). */
    static const int reward[16][4] = {
        {2, 1, 0, 7}, {0, 0, 0, 5}, {4, 0, 0, 3}, {3, 3, 2, 8},
        {3, 4, 3, 5}, {1, 10, 5, 2}, {7, 2, 2, 9}, {10, 0, 0, 2},
        {5, 0, 0, 8}, {0, 0, 0, 10}, {0, 0, 2, 10}, {0, 4, 2, 5},
        {0, 6, 4, 8}, {5, 1, 1, 3}, {5, 1, 1, 3}, {1, 1, 2, 1}
    };
    enum {VICTORY, INTEL, SUPPLY, REINFORCE};
    int delta[2][4] = {{0}};
    if (in) {
        for (int side = 0; side < 2; side++) {
            const unsigned *kill = in->faction_kills[side];
            int light = (uint8_t)kill[1], other = (uint8_t)(kill[2] + kill[3]) + (uint8_t)kill[4];
            int assault = (uint8_t)kill[5], heavy = (uint8_t)kill[6];
            delta[side][INTEL] -= light;
            delta[side][REINFORCE] -= light + other + 4 * assault + 6 * heavy;
            delta[1 - side][VICTORY] += light + other + 2 * assault + 3 * heavy;
        }
    }
    int north = c->type == 0;
    int north_attacks = north == (c->stat[15] != 0);
    unsigned type = (unsigned)c->stat[11] & 15u;
    int unit = c->stat[7], winner = north_won ? 0 : 1;
    delta[winner][VICTORY] += reward[type][3];
    if (north_won == north_attacks) delta[winner][INTEL] += reward[type][0];
    delta[winner][SUPPLY] += reward[type][1];
    delta[winner][REINFORCE] += reward[type][2] + 10;
    delta[1 - winner][REINFORCE] += 5;
    if (north_attacks && north_won && type == 5 && unit == 5) delta[0][SUPPLY] += reward[type][1];
    if (!north_attacks && north_won && type == 11 && unit == 0) delta[0][VICTORY] += 10;
    if (!north_attacks && !north_won && type == 7 && unit == 15) delta[1][INTEL]++;
    if (!north_attacks && !north_won && type == 8 && unit == 18) delta[1][VICTORY] += 10;
    for (int side = 0; side < 2; side++)
        for (int i = 0; i < 4; i++)
            c->a8c[side * 4 + i] = (int32_t)((uint32_t)c->a8c[side * 4 + i] + (uint32_t)delta[side][i]);
    unsigned region = (unsigned)c->stat[14];
    if (region < sizeof c->front / sizeof c->front[0]) c->front[region] += north_won ? 0.01f : -0.01f;
}

int debrief_score(career_char *c, int cls, int outcome, const debrief_in *in, debrief_list *out)
{
    int32_t medals_before[14] = {0};
    if (c && out) memcpy(medals_before, c->aac, sizeof medals_before);
    int kills = in ? in->kills : 0, deaths = in ? in->deaths : 0;
    int complete_pays = 1, kills_before = 0, bonus = 0, kill_bonus = 0, death_pen = 0, objs = 0;
    int award_mission = 0;
    if (c && cls == 0) {
        int mission = c->stat[11];
        int first = c->stat[10] == mission;   /* bVar7, read before the reached mission moves on */
        if (outcome == 2) {
            complete_pays = first;
            if (first) {
                award_mission = 1;
                /* case 2 under (tour || bVar7): 0x100e00be .. 0x100e0154 */
                c->stat[4]++; c->stat[5]++;
                bonus += 100;
                c->stat[0x10]++; c->stat[0x11]++; c->stat[3]++;
                c->stat[0x19] = (int32_t)((uint32_t)c->stat[0x19] << 6 | (uint32_t)(kills & 0x3f));
                medal_counts(c, kills);
                /* the done objectives of order 1 / 2, 100 each (0x100e12df) */
                for (int i = 0; in && i < in->n; i++)
                    if (in->o[i].done && (in->o[i].order == 1 || in->o[i].order == 2)) objs += 100;
                /* 0x100e01eb: stat 0x12 counts on while HGCAR +0x138 (u16) is above 0, else it goes back to 0 */
                if (in && (in->crit_zones & 0xffff) > 0) c->stat[0x12]++;
                else c->stat[0x12] = 0;
            }
            /* 0x100e1398: kills above the mission's best */
            int prev = best_get(c, mission);
            if (kills > prev) {
                kills_before = prev;
                kill_bonus = (kills - prev) * 50;
                c->stat[6] += kills - prev;
                best_set(c, mission, kills);
            } else kills_before = kills;
        } else {
            /* 0x100e118d: the other outcomes */
            if (c->stat[0x10] == mission) c->stat[0x10]++;
            c->stat[0x11] = 0; c->stat[5] = 0; c->stat[0x12] = 0; c->stat[0x13] = 0; c->stat[0x17] = 0;
            c->stat[0x19] = (int32_t)((uint32_t)c->stat[0x19] << 6);
        }
        c->stat[0] += bonus + kill_bonus + death_pen + objs;   /* 0x100e145b */
    } else if (c && cls == 1) {
        /* the tour of duty (0x10111178a = 1): stat 11 is the mission type played */
        int type = c->stat[11];
        tour_result(c, (c->type == 0) == (outcome == 2), in);
        if (outcome == 2) {
            award_mission = 1;
            /* 0x100e003f: the type's bonus */
            bonus += type == 6 ? 200 : type == 7 ? 50 : type == 8 ? 150 : 0;
            /* 0x100e00be .. 0x100e0154 */
            c->stat[4]++;
            career_update_tour_rank(c);   /* the original's stat 4 setter reevaluates before adding the current mission */
            c->stat[5]++;
            bonus += 100;
            c->stat[0x10]++; c->stat[0x11]++; c->stat[3]++;
            c->stat[0x19] = (int32_t)((uint32_t)c->stat[0x19] << 6 | (uint32_t)(kills & 0x3f));
            /* 0x100e0159: the campaign stats by type (byte table 0x100e2142, jumps 0x100e212e) */
            switch (type) {
            case 0: c->stat[0x15]++; c->stat[0x16] += kills; break;
            case 5: c->stat[0x18]++; break;
            case 7: c->stat[0x14]++; break;
            case 0xc: c->stat[0x17] = kills; break;
            }
            if (in && (in->crit_zones & 0xffff) > 0) c->stat[0x12]++;
            else c->stat[0x12] = 0;
            medal_counts(c, kills);
        } else {
            /* 0x100e118d */
            if (c->stat[0x10] == type) c->stat[0x10]++;
            c->stat[0x11] = 0; c->stat[5] = 0; c->stat[0x12] = 0; c->stat[0x13] = 0; c->stat[0x17] = 0;
            c->stat[3]++;
            c->stat[0x19] = (int32_t)((uint32_t)c->stat[0x19] << 6);
            switch (type) {   /* 0x100e124a */
            case 0: c->stat[0x15] = 0; c->stat[0x16] = 0; break;
            case 5: c->stat[0x18] = 0; break;
            case 7: c->stat[0x14] = 0; break;
            }
        }
        /* 0x100e12df: every done objective of order 1 / 2 pays 100, whatever the outcome */
        for (int i = 0; in && i < in->n; i++)
            if (in->o[i].done && (in->o[i].order == 1 || in->o[i].order == 2)) objs += 100;
        /* 0x100e143b: every kill 50, every death -50 */
        kill_bonus = kills * 50;
        death_pen = deaths * -50;
        c->stat[0] += bonus + kill_bonus + death_pen + objs;
        c->stat[6] += kills;   /* 0x100e2023: the Tour counts every mission's kills */
    }
    unsigned abilities = 0;
    if (award_mission) {
        if (in && in->design_stealth > 5) c->stat[0x13]++;
        else c->stat[0x13] = 0;
        abilities = pilot_awards(c, in);
    }
    if (out) {
        memset(out, 0, sizeof *out);
        /* 0x100e35cc: the objectives with text and order 1 or 2 */
        for (int i = 0; in && i < in->n && out->n < DEBRIEF_MAX; i++) {
            const debrief_obj *o = &in->o[i];
            if (!o->text[0] || (o->order != 1 && o->order != 2)) continue;
            snprintf(out->item[out->n].text, sizeof out->item[out->n].text, "%s", o->text);
            out->item[out->n].cat = o->done ? 2 : 1;
            out->item[out->n].value = o->done && complete_pays ? 100 : 0;   /* 0x100b9fad, [0x35] and [0x37] */
            out->n++;
        }
        out->bonus = bonus;                         /* var 0x1d */
        out->kill_bonus = (kills - kills_before) * 50;
        out->death_penalty = deaths * -50;
        out->total = out->bonus + out->kill_bonus + out->death_penalty;
        for (int i = 0; i < out->n; i++) out->total += out->item[i].value;
        out->career = c ? c->stat[0] : 0;
        out->abilities = abilities;
        if (c)
            for (int i = 0; i < 14; i++)
                if (c->aac[i] > medals_before[i]) out->medals |= 1u << i;
        out->valid = 1;
    }
    return bonus + kill_bonus + death_pen + objs;
}
