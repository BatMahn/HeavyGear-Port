#include "mpscreens.h"
#include "randmsn.h"
#include "bytes.h"
#include "objectives.h"
#include "squad.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the lobby's own messages, before the sim takes the session over (the port's; ANET's lobby traffic isn't traced):
 * CH carries chat, MV carries a preview or asks for it, MS launches a single mission, and RD marks a guest ready.
 * MR announces the series length and mission number. Series use ML for launch and include the mission number in RD.
 * RC advertises regeneration support and the pilot's faction. RF carries the host's faction roster. */
#define MS_TYPES 11
#define MP_GEAR_CHOICES 32
#define MP_LAN_CAPACITY 8

typedef struct {
    int id, ready, format, gear, regeneration, southern;
} lobby_player;

struct mps {
    hg_archive *a;
    char player[17];
    int southern, factions_dirty;
    unsigned faction_revision;
    net_find *find;
    net_session ses[NET_MAX_SESSIONS];
    int nses, sel;
    net *n;
    unsigned join_since;
    char game[33];
    int count, mission_number; /* B49's total and the current mission */
    int type_i;                /* B46's mission type (index into types[]) */
    int ms_type;               /* the mission the host sent */
    unsigned ms_seed;
    int have_ms, ready, launched, sent_capabilities;
    unsigned preview_rev;
    char preview[BRF_TEXT + 1];
    int gear_count, gear_choice;
    char gear_names[MP_GEAR_CHOICES][32];
    lobby_player guest[NET_MAX_PLAYERS];
    int reject_id;
    unsigned char round_gears[NET_MAX_PLAYERS];
    int round_ids[NET_MAX_PLAYERS], round_count;
    int round_rules;
    char chat[8][96];
    int nchat;
    char lobby_error[128];
    char scenario[16];
    brf_debrief after[2];
    char result_title[129], results[1024], result_objectives[1024], result_stats[256];
};

/* the multiplayer mission types: the generator's type list (0 .. 9) and free for all (0xd, M99MSCN1) */
static const int types[MS_TYPES] = {0xd, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9};

static void gear_choices(mps *m)
{
    snprintf(m->gear_names[0], sizeof m->gear_names[0], "Mission default");
    m->gear_count = 1;
    for (int i = 1; i < MP_GEAR_CHOICES; i++) {
        const char *stock = squad_stock_gear(i - 1);
        if (!stock) break;
        m->gear_count = i + 1;
        size_t len = 0;
        uint8_t *data = hga_load(m->a, stock, "GDF", &len, NULL);
        int side;
        if (data && squad_gear_info(data, len, &side, m->gear_names[i], sizeof m->gear_names[i]) < 0)
            m->gear_names[i][0] = 0;
        free(data);
    }
}

mps *mps_open(hg_archive *a, const char *player, int southern)
{
    mps *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->a = a;
    m->southern = southern;
    snprintf(m->player, sizeof m->player, "%s", player && player[0] ? player : "Player");
    m->count = m->mission_number = 1;
    m->sel = 0;
    gear_choices(m);
    return m;
}

void mps_leave(mps *m)
{
    if (!m) return;
    if (m->n) net_close(m->n);
    m->n = NULL;
    m->have_ms = m->ready = m->launched = m->sent_capabilities = 0;
    m->count = m->mission_number = 1;
    memset(m->guest, 0, sizeof m->guest);
    memset(m->round_gears, 0, sizeof m->round_gears);
    m->round_count = m->reject_id = m->round_rules = 0;
    m->preview_rev = m->faction_revision = 0;
    m->factions_dirty = 0;
    m->preview[0] = 0;
    m->nchat = 0;
}

void mps_close(mps *m)
{
    if (!m) return;
    mps_leave(m);
    net_find_close(m->find);
    free(m);
}

static void chat_add(mps *m, const char *line)
{
    if (m->nchat == 8) { memmove(m->chat[0], m->chat[1], sizeof m->chat[0] * 7); m->nchat = 7; }
    snprintf(m->chat[m->nchat++], sizeof m->chat[0], "%.*s", (int)sizeof m->chat[0] - 1, line);
}

static const char *type_name(int t)
{
    const char *s = rmg_type_name(t);
    return s && s[0] ? s : t == 0xd ? "Free For All" : "Mission";
}

static int guest_index(const mps *m, int id)
{
    for (int i = 0; i < NET_MAX_PLAYERS; i++) if (m->guest[i].id == id) return i;
    return -1;
}

/* Unknown factions fall back to the previous port's roster rules. */
static int roster_faction(const mps *m, int id)
{
    if (id == net_me(m->n)) return m->southern;
    int j = guest_index(m, id);
    return j >= 0 && m->guest[j].regeneration ? m->guest[j].southern : -1;
}

static int roster_ally(const mps *m, const net_player *pl, int count, int index)
{
    int host = net_is_host(m->n);
    int team_game = host ? types[m->type_i] != 0xd : m->preview_rev && m->ms_type != 0xd;
    int me = -1, all_factions = 1, stock = 1;
    for (int i = 0; i < count; i++) {
        if (pl[i].id == net_me(m->n)) me = i;
        if (roster_faction(m, pl[i].id) < 0) all_factions = 0;
        int j = host ? guest_index(m, pl[i].id) : -1;
        if (j >= 0 && m->guest[j].ready && m->guest[j].format < 4) stock = 0;
    }
    if (me < 0) return 0;
    if (all_factions) return !team_game || roster_faction(m, pl[index].id) == m->southern;
    return stock && team_game ? me % 2 == index % 2 : me == index;
}

static void roster_text(const mps *m, char *out, size_t n, int allies)
{
    net_player pl[NET_MAX_PLAYERS];
    int k = m->n ? net_players(m->n, pl) : 0;
    out[0] = 0;
    for (int i = 0; i < k; i++) {
        if (roster_ally(m, pl, k, i) != allies) continue;
        int j = guest_index(m, pl[i].id);
        int rd = j >= 0 && m->guest[j].ready;
        size_t l = strlen(out);
        snprintf(out + l, n - l, "%s%s%s%s\n", pl[i].id == m->reject_id ? "> " : "",
                 pl[i].name, pl[i].id == 1 ? " (host)" : "", rd ? " - ready" : "");
    }
    int team_game = net_is_host(m->n) ? types[m->type_i] != 0xd : m->preview_rev && m->ms_type != 0xd;
    if (!allies && !out[0] && team_game && k > 0)
        snprintf(out, n, "Computer Opponent\n");
}

static void chat_text(const mps *m, char *out, size_t n)
{
    out[0] = 0;
    for (int i = 0; i < m->nchat; i++) { size_t l = strlen(out); snprintf(out + l, n - l, "%s\n", m->chat[i]); }
}

static int can_ready(const mps *m)
{
    return net_me(m->n) && !m->ready && (m->mission_number == 1 ||
           (net_round_number(m->n) == m->mission_number && net_started(m->n) == 0));
}

static void send_ready(mps *m)
{
    unsigned char ready[5] = {'R', 'D', (unsigned char)m->gear_choice, 1, (unsigned char)m->mission_number};
    if (!net_send(m->n, 1, 1, ready, m->count > 1 ? 5 : 4)) m->ready = 1;
    else chat_add(m, "The session is busy. Try Ready again.");
}

static void show(mps *m, shell *sh, int state)
{
    char t[1024];
    switch (state) {
    case 0x24:   /* B36: SLIST's inner box (1, 3)-(138, 236) at (31, 50), PLAYR (194, 53), CHATB's CLIST at (65, 357) */
        t[0] = 0;
        for (int i = 0; i < m->nses; i++) {
            size_t l = strlen(t);
            snprintf(t + l, sizeof t - l, "%s%s %d/%d\n", i == m->sel ? ">" : " ", m->ses[i].name, m->ses[i].players,
                     m->ses[i].max);
        }
        if (!m->nses) snprintf(t, sizeof t, "No games found");
        shell_area_set(sh, 0, 32, 53, 169, 286, 0xfe, t);
        if (m->nses && m->sel < m->nses)
            snprintf(t, sizeof t, "%s\n%s:%d", m->ses[m->sel].name, m->ses[m->sel].host, m->ses[m->sel].port);
        else snprintf(t, sizeof t, "%s", m->player);
        shell_area_set(sh, 1, 194, 53, 340, 287, 0xfe, t);
        chat_text(m, t, sizeof t);
        shell_area_set(sh, 2, 65, 357, 495, 440, 0xfe, t);
        break;
    case 0x31:   /* B49 at LOCXY (192, 116): COUNT's inner (37, 1)-(145, 22) at (33, 149) */
        snprintf(t, sizeof t, "%d", m->count);
        shell_area_set(sh, 0, 316 - (m->count < 10 ? 4 : 8), 116 + 149 + 3,
                       192 + 33 + 145, 116 + 149 + 22, 0xfe, t);
        break;
    case 0x2e: case 0x2f: {   /* B46 / B47: ENEMY (29, 40), FREND (292 / 269, 40), MISSN (144, 178), _DESC (33, 207) */
        roster_text(m, t, sizeof t, 1);
        shell_area_set(sh, 0, state == 0x2e ? 292 : 269, 40, 606, 142, 0xfe, t);
        roster_text(m, t, sizeof t, 0);
        shell_area_set(sh, 1, 29, 40, 223, 142, 0xfe, t);
        int ty = state == 0x2e ? types[m->type_i] : m->have_ms || m->preview_rev ? m->ms_type : -1;
        shell_area_set(sh, 2, 144 + 4, 178 + 2, 325, 202, 0xfe, ty >= 0 ? type_name(ty) : "Waiting for the host");
        const char *brief = m->preview[0] ? m->preview :
                            !net_me(m->n) ? "Joining game..." : "Waiting for the mission briefing.";
        if (m->count > 1) {
            snprintf(t, sizeof t, "Mission %d of %d\n%.*s", m->mission_number, m->count,
                     (int)sizeof t - 40, brief);
            brief = t;
        }
        shell_area_set(sh, 3, 33 + 4, 207 + 4, 435, 332, 0xfe, brief);
        chat_text(m, t, sizeof t);
        shell_area_set(sh, 4, 65 + 1, 357 + 1, 65 + 430, 357 + 84, 0xfe, t);
        shell_tbox_set(sh, 0, 496, 316, 597, 337, m->gear_names[m->gear_choice]);
        if (state == 0x2e) shell_disable(sh, "B46RJCT", !m->reject_id);
        else shell_disable(sh, "B47REDY", !can_ready(m));
        break;
    }
    case 0x27:   /* B39: STTUS (56, 47), AFTER (360, 53) */
        shell_area_set(sh, 0, 56 + 4, 47 + 2, 293, 68, 0xfe, m->result_title);
        shell_area_set(sh, 1, 360 + 4, 53 + 4, 612, 416, 0xfe, m->results);
        shell_area_set(sh, 2, 29 + 4, 95 + 4, 321, 271, 0xfe, m->result_objectives);
        shell_area_set(sh, 3, 28 + 4, 302 + 4, 320, 416, 0xfe, m->result_stats);
        break;
    }
}

static int cooperative_roster(const mps *m, int type)
{
    if (type == 0xd || !m->n) return 0;
    net_player players[NET_MAX_PLAYERS];
    int count = net_players(m->n, players);
    for (int i = 0; i < count; i++)
        if (roster_faction(m, players[i].id) != m->southern) return 0;
    return count > 0;
}

static int mission_briefing(mps *m, int type, unsigned seed, int cooperative, int launch)
{
    /* Retail's same-faction LAN rounds use the 'C' templates with USERSTAR and COMPUT01. */
    rmg r = {.mode = cooperative ? 1 : 2, .type = type, .seed = seed, .p5 = cooperative && m->southern};
    int ok = launch ? rmg_generate(&r, m->a) : rmg_preview(&r, m->a);
    snprintf(m->preview, sizeof m->preview, "%s", ok ? r.brf.summary : "No briefing is available.");
    if (ok && launch) {
        snprintf(m->scenario, sizeof m->scenario, "%s", r.scenario);
        memset(m->after, 0, sizeof m->after);
        for (int i = 0; i < r.brf.ndebrief && i < 2; i++) m->after[i] = r.brf.debrief[i];
    }
    return ok;
}

static int mission_wire(unsigned char *packet, char tag, int type, unsigned seed)
{
    packet[0] = 'M';
    packet[1] = tag;
    packet[2] = (unsigned char)type;
    for (int i = 0; i < 4; i++) packet[3 + i] = (unsigned char)(seed >> (i * 8));
    return 7;
}

static void send_preview(mps *m, int who)
{
    unsigned char msg[11];
    int n = mission_wire(msg, 'V', types[m->type_i], m->ms_seed);
    for (int i = 0; i < 4; i++) msg[n++] = (unsigned char)(m->preview_rev >> (i * 8));
    net_send(m->n, who, 1, msg, n);
}

static void send_briefing(mps *m, int who)
{
    if (m->count > 1) {
        unsigned char series[4] = {'M', 'R', (unsigned char)m->count, (unsigned char)m->mission_number};
        net_send(m->n, who, 1, series, sizeof series);
    }
    send_preview(m, who);
}

static void change_mission(mps *m)
{
    m->ms_seed = net_ms() ^ (0x5a17u + ++m->preview_rev * 3571u);
    int type = types[m->type_i];
    mission_briefing(m, type, m->ms_seed, cooperative_roster(m, type), 0);
    send_briefing(m, 0);
}

static void sync_guests(mps *m)
{
    net_player players[NET_MAX_PLAYERS];
    int count = net_players(m->n, players);
    for (int i = 0; i < NET_MAX_PLAYERS; i++) {
        int id = m->guest[i].id;
        if (!id) continue;
        int j = 0;
        while (j < count && players[j].id != id) j++;
        if (j == count) {
            m->factions_dirty = 1;
            m->guest[i] = (lobby_player){0};
            if (m->reject_id == id) m->reject_id = 0;
        }
    }
    for (int i = 0; i < count; i++) {
        int id = players[i].id;
        if (id == net_me(m->n) || guest_index(m, id) >= 0) continue;
        int slot = guest_index(m, 0);
        if (slot >= 0) {
            m->guest[slot].id = id;
            m->factions_dirty = 1;
            send_briefing(m, id);
        }
    }
}

static void send_factions(mps *m)
{
    if (!m->factions_dirty) return;
    net_player players[NET_MAX_PLAYERS];
    int count = net_players(m->n, players);
    unsigned char message[6 + 3 * NET_MAX_PLAYERS] = {'R', 'F'};
    unsigned revision = m->faction_revision + 1;
    for (int i = 0; i < 4; i++) message[2 + i] = (unsigned char)(revision >> (8 * i));
    for (int i = 0; i < count; i++) {
        int id = players[i].id, faction = roster_faction(m, id);
        message[6 + i * 3] = (unsigned char)id;
        message[7 + i * 3] = (unsigned char)(id >> 8);
        message[8 + i * 3] = faction < 0 ? 0xff : (unsigned char)faction;
    }
    if (net_send(m->n, 0, 1, message, 6 + 3 * count)) return;
    m->faction_revision = revision;
    m->factions_dirty = 0;
    int type = types[m->type_i];
    mission_briefing(m, type, m->ms_seed, cooperative_roster(m, type), 0);
}

static void receive_factions(mps *m, const unsigned char *message, int size)
{
    unsigned revision = rd_u32(message + 2);
    int count = (size - 6) / 3;
    if (revision <= m->faction_revision || count > NET_MAX_PLAYERS || size != 6 + count * 3) return;
    m->faction_revision = revision;
    memset(m->guest, 0, sizeof m->guest);
    for (int i = 0; i < count; i++) {
        int faction = message[8 + i * 3];
        m->guest[i].id = rd_u16(message + 6 + i * 3);
        m->guest[i].regeneration = faction <= 1;
        m->guest[i].southern = faction == 1;
    }
    if (m->preview_rev && !m->have_ms)
        mission_briefing(m, m->ms_type, m->ms_seed, cooperative_roster(m, m->ms_type), 0);
}

static void pick_gear(mps *m, shell *sh, int step)
{
    int n = m->gear_count;
    if (m->ready && step) return;
    do { m->gear_choice = (m->gear_choice + step + n) % n; } while (!m->gear_names[m->gear_choice][0]);
    shell_set_lobby_gear(sh, squad_stock_gear(m->gear_choice - 1));
}

void mps_enter(mps *m, shell *sh, int state)
{
    if (!m) return;
    if (state == 0x15) {   /* B21's list: the port's one connection */
        /* the popup at MPLOC (170, 98): _LIST (31, 33), its selection bar SELCT (0, 47)-(198, 78) on the first item */
        shell_area_set(sh, 0, 170 + 31 + 6, 98 + 33 + 47 + 8, 170 + 31 + 198, 98 + 33 + 78, 0xfe, "LAN (UDP/IP)");
        return;
    }
    if (state == 0x24) {
        mps_leave(m);
        if (m->lobby_error[0]) {
            chat_add(m, m->lobby_error);
            m->lobby_error[0] = 0;
        }
        if (!m->find) m->find = net_find_open(NET_DEFAULT_PORT);
    }
    if (state == 0x31) {
        char nm[40];
        snprintf(nm, sizeof nm, "%.15s's game", m->player);
        shell_edit_set(sh, 192 + 33 + 2, 116 + 42, 192 + 218, 116 + 60, 0x10, nm);
    }
    if (state == 0x24) shell_edit_set(sh, 65 + 1, 357 + 86, 65 + 430, 357 + 109, 60, "");
    if (state == 0x2e || state == 0x2f) {
        shell_edit_set(sh, 65 + 1, 357 + 86, 65 + 430, 357 + 109, 60, "");
        pick_gear(m, sh, 0);
    }
    show(m, sh, state);
}

static int load_round_gears(mps *m, const unsigned char *msg, int size)
{
    m->round_count = 0;
    m->round_rules = 0;
    memset(m->round_gears, 0, sizeof m->round_gears);
    if (size == 7) return 1;
    int n = msg[7];
    int end = 8 + 3 * n;
    if (n < 1 || n > NET_MAX_PLAYERS || (size != end &&
        (size != end + 1 || msg[end] < NET_RULES_STOCK || msg[end] > NET_RULES_COOPERATIVE))) return 0;
    if (size > end) m->round_rules = msg[end];
    for (int i = 0; i < n; i++) {
        int id = rd_u16(msg + 8 + i * 3), encoded = msg[10 + i * 3];
        int gear = m->round_rules >= NET_RULES_REGENERATION ? encoded & NET_GEAR_INDEX_MASK : encoded;
        if (!id || gear >= m->gear_count || !m->gear_names[gear][0]) return 0;
        m->round_ids[i] = id;
        m->round_gears[i] = (unsigned char)encoded;
    }
    m->round_count = n;
    return 1;
}

static int gear_roster_matches(const mps *m)
{
    if (!m->round_count) return 1;
    net_player players[NET_MAX_PLAYERS];
    if (net_round_players(m->n, players) != m->round_count) return 0;
    for (int i = 0; i < m->round_count; i++)
        if (players[i].id != m->round_ids[i]) return 0;
    return 1;
}

int mps_tick(mps *m, shell *sh, int state)
{
    if (!m) return -1;
    if (state == 0x27 && m->n) {
        /* Keep retransmitting the final mission messages while peers reach their debriefing. */
        unsigned char msg[NET_MAX_MSG];
        net_poll(m->n);
        while (net_recv(m->n, NULL, msg, sizeof msg) >= 0) {}
        return -1;
    }
    if (state == 0x24 && m->find) {
        net_find_poll(m->find);
        m->nses = net_find_list(m->find, m->ses, NET_MAX_SESSIONS);
        if (m->sel >= m->nses) m->sel = m->nses ? m->nses - 1 : 0;
        show(m, sh, state);
        return -1;
    }
    if ((state != 0x2e && state != 0x2f) || !m->n || m->launched) return -1;
    net_poll(m->n);
    if (net_started(m->n) < 0) {
        snprintf(m->lobby_error, sizeof m->lobby_error, "%s",
                 net_removed(m->n) ? "The host removed you from the game." : "The host has left.");
        return 0x24;
    }
    if (state == 0x2f && !net_me(m->n) && net_ms() - m->join_since >= 5000) {
        snprintf(m->lobby_error, sizeof m->lobby_error, "The game did not accept the connection.");
        return 0x24;
    }
    if (state == 0x2e) sync_guests(m);
    else if (net_me(m->n) && !m->sent_capabilities) {
        const unsigned char capabilities[3] = {'R', 'C', (unsigned char)m->southern};
        if (!net_send(m->n, 1, 1, capabilities, sizeof capabilities)) m->sent_capabilities = 1;
    }
    unsigned char b[NET_MAX_MSG];
    int from, l;
    while ((l = net_recv(m->n, &from, b, sizeof b - 1)) >= 0) {
        if (l >= 2 && b[0] == 'C' && b[1] == 'H') {
            b[l] = 0;
            chat_add(m, (const char *)b + 2);
        } else if (state == 0x2f && from == 1 && l == 11 && b[0] == 'M' && b[1] == 'V' && !m->have_ms &&
                   rd_u32(b + 7) > m->preview_rev) {
            m->preview_rev = rd_u32(b + 7);
            m->ms_type = b[2];
            m->ms_seed = rd_u32(b + 3);
            mission_briefing(m, m->ms_type, m->ms_seed, cooperative_roster(m, m->ms_type), 0);
        } else if (state == 0x2f && from == 1 && l == 4 && b[0] == 'M' && b[1] == 'R') {
            if (b[2] < 2 || b[2] > NET_MAX_ROUNDS || b[3] < m->mission_number || b[3] > b[2]) continue;
            const int resend_ready = m->ready && m->count == 1;
            m->count = b[2];
            m->mission_number = b[3];
            if (resend_ready) {
                m->ready = 0;
                if (can_ready(m)) send_ready(m);
            }
        } else if (state == 0x2f && from == 1 && l >= 7 && b[0] == 'M' && (b[1] == 'S' || b[1] == 'L')) {
            if (b[1] == 'L') {
                if (m->count <= 1 || b[l - 1] != m->mission_number) continue;
                l--;
            } else if (m->count > 1) continue;
            m->ms_type = b[2];
            m->ms_seed = rd_u32(b + 3);
            if (!load_round_gears(m, b, l)) {
                snprintf(m->lobby_error, sizeof m->lobby_error, "The game's selected gears could not be loaded.");
                return 0x24;
            }
            m->have_ms = 1;
        } else if (state == 0x2e && l == 2 && b[0] == 'M' && b[1] == 'V') {
            if (guest_index(m, from) >= 0) send_briefing(m, from);
        } else if (state == 0x2f && l >= 6 && from == 1 && b[0] == 'R' && b[1] == 'F') {
            receive_factions(m, b, l);
        } else if (state == 0x2e && l == 3 && b[0] == 'R' && b[1] == 'C' && b[2] <= 1) {
            int i = guest_index(m, from);
            if (i >= 0) {
                m->guest[i].regeneration = 1;
                m->guest[i].southern = b[2];
                m->factions_dirty = 1;
            }
        } else if (state == 0x2e && l >= 2 && l <= 5 && b[0] == 'R' && b[1] == 'D') {
            int i = guest_index(m, from), gear = l >= 3 ? b[2] : 0;
            if (i < 0 || gear >= m->gear_count || !m->gear_names[gear][0]) continue;
            if (l == 5 && (b[3] != 1 || b[4] != m->mission_number)) continue;
            if (l < 5 && m->mission_number > 1) continue;
            m->guest[i].ready = 1;
            m->guest[i].format = l == 4 && b[3] != 1 ? 3 : l;
            m->guest[i].gear = gear;
        }
    }
    if (state == 0x2e) send_factions(m);
    show(m, sh, state);
    if (state == 0x2f && net_started(m->n) > 0 && m->have_ms &&
        net_round_number(m->n) == (m->count > 1 ? m->mission_number : 0)) {
        int cooperative = m->round_rules == NET_RULES_COOPERATIVE;
        if (!gear_roster_matches(m) || !mission_briefing(m, m->ms_type, m->ms_seed, cooperative, 1)) {
            snprintf(m->lobby_error, sizeof m->lobby_error, "The mission couldn't be generated.");
            return 0x24;
        }
        m->launched = 1;
        return -2;
    }
    return -1;
}

void mps_pick_guest(mps *m, shell *sh, int x, int y)
{
    int allies = x >= 292 && x <= 606;
    if (!m || !m->n || !net_is_host(m->n) || (!allies && (x < 29 || x > 223)) || y < 40 || y > 142) return;
    int row = (y - 40) / 14;
    net_player players[NET_MAX_PLAYERS];
    int count = net_players(m->n, players);
    for (int i = 0; i < count; i++) {
        if (roster_ally(m, players, count, i) != allies) continue;
        if (!row--) {
            m->reject_id = players[i].id == net_me(m->n) ? 0 : players[i].id;
            show(m, sh, 0x2e);
            break;
        }
    }
}

int mps_action(mps *m, shell *sh, int act, int dir, const char *text)
{
    if (!m) return -1;
    char err[128];
    switch (act) {
    case 0: return 0x3a;   /* B21 accept: the connection's state (the port's one: B58, then the lobby) */
    case 2: {              /* B36 join (FUN_100da0fa -> 0x2f) */
        if (m->sel < 0 || m->sel >= m->nses) return -1;
        m->n = net_join(m->ses[m->sel].host, m->ses[m->sel].port, m->player, err, sizeof err);
        if (!m->n) { chat_add(m, err); show(m, sh, 0x24); return -1; }
        m->join_since = net_ms();
        net_set_session(m->n, m->ses[m->sel].name, m->ses[m->sel].max);
        return 0x2f;
    }
    case 3: mps_leave(m); return -1;
    case 4: {              /* B49 create (FUN_100d37b7): the session hosted under the entry's name */
        snprintf(m->game, sizeof m->game, "%s", text && text[0] ? text : m->player);
        m->n = net_host(NET_DEFAULT_PORT, m->player, err, sizeof err);
        if (!m->n) { snprintf(m->lobby_error, sizeof m->lobby_error, "%s", err); return 0x24; }
        net_set_session(m->n, m->game, MP_LAN_CAPACITY);
        change_mission(m);
        return 0x2e;
    }
    case 6: {              /* B46 launch: the mission generated, its seed to all, the session started */
        if (!m->n) return -1;
        net_player pl[NET_MAX_PLAYERS];
        int count = net_players(m->n, pl);
        int all_current = 1, all_rules = 1, all_regenerate = 1;
        for (int i = 0; i < count; i++) {
            if (pl[i].id == net_me(m->n)) continue;
            int j = guest_index(m, pl[i].id);
            if (j < 0 || !m->guest[j].ready) {
                chat_add(m, "Waiting for every player to be ready.");
                show(m, sh, 0x2e);
                return -1;
            }
            if (m->count > 1 && m->guest[j].format < 5) {
                chat_add(m, "All players need the current port for a mission series.");
                show(m, sh, 0x2e);
                return -1;
            }
            if (m->guest[j].format < 3) all_current = 0;
            if (m->guest[j].format < 4) all_rules = 0;
            if (!m->guest[j].regeneration) all_regenerate = 0;
        }
        int ty = types[m->type_i];
        int cooperative = all_rules && all_regenerate && cooperative_roster(m, ty);
        if (!mission_briefing(m, ty, m->ms_seed, cooperative, 1)) {
            chat_add(m, "The mission couldn't be generated.");
            show(m, sh, 0x2e);
            return -1;
        }
        const int series = m->count > 1;
        unsigned char b[10 + NET_MAX_PLAYERS * 3];
        int bytes = mission_wire(b, series ? 'L' : 'S', ty, m->ms_seed);
        if (all_current) {
            b[bytes++] = (unsigned char)count;
            for (int i = 0; i < count; i++) {
                int id = pl[i].id, j = guest_index(m, id);
                b[bytes++] = (unsigned char)id;
                b[bytes++] = (unsigned char)(id >> 8);
                int gear = j >= 0 ? m->guest[j].gear : m->gear_choice;
                if (all_rules && all_regenerate && roster_faction(m, id) == 1) gear |= NET_GEAR_SOUTH;
                b[bytes++] = (unsigned char)gear;
            }
            if (all_rules)
                b[bytes++] = cooperative ? NET_RULES_COOPERATIVE : all_regenerate ? NET_RULES_REGENERATION : NET_RULES_STOCK;
        }
        load_round_gears(m, b, bytes);
        if (series) b[bytes++] = (unsigned char)m->mission_number;
        if (net_send(m->n, 0, 1, b, bytes)) {
            chat_add(m, "The session is busy. Try Launch again.");
            show(m, sh, 0x2e);
            return -1;
        }
        net_start(m->n, series ? m->mission_number : 0);
        for (int i = 0; i < 20; i++) net_poll(m->n);
        m->launched = 1;
        return -2;
    }
    case 7: mps_leave(m); return 0x24;
    case 8:                /* B47 ready */
        if (can_ready(m)) {
            send_ready(m);
            show(m, sh, 0x2f);
        }
        return -1;
    case 9:
        m->sel += dir;
        if (m->sel < 0) m->sel = 0;
        if (m->sel >= m->nses) m->sel = m->nses ? m->nses - 1 : 0;
        show(m, sh, 0x24);
        return -1;
    case 12:
        m->count += dir;
        if (m->count < 1) m->count = 1;
        if (m->count > NET_MAX_ROUNDS) m->count = NET_MAX_ROUNDS;
        show(m, sh, 0x31);
        return -1;
    case 13:
        m->type_i = (m->type_i + dir + MS_TYPES) % MS_TYPES;
        change_mission(m);
        show(m, sh, 0x2e);
        return -1;
    case 14: {
        if (!text || !text[0]) return -1;
        char line[96];
        snprintf(line, sizeof line, "%s: %s", m->player, text);
        chat_add(m, line);
        shell_edit_set(sh, 65 + 1, 357 + 86, 65 + 430, 357 + 109, 60, "");   /* CHATB's CTEXT, emptied */
        show(m, sh, m->n ? (net_is_host(m->n) ? 0x2e : 0x2f) : 0x24);
        if (m->n) {
            unsigned char b[100];
            size_t l = strlen(line);
            b[0] = 'C'; b[1] = 'H';
            memcpy(b + 2, line, l);
            net_send(m->n, 0, 1, b, (int)l + 2);
        }
        return -1;
    }
    case 15: /* The two setup screens share the stock gear catalog. */
        if (!m->n) return -1;
        pick_gear(m, sh, dir);
        show(m, sh, net_is_host(m->n) ? 0x2e : 0x2f);
        return -1;
    case 16:
        if (m->reject_id && !net_remove_player(m->n, m->reject_id)) {
            m->reject_id = 0;
            sync_guests(m);
            show(m, sh, 0x2e);
        }
        return -1;
    case 17: {             /* B39 Continue */
        if (!m->n || net_started(m->n) < 0 || m->mission_number >= m->count) return 0x24;
        const int host = net_is_host(m->n);
        if (host && net_next_round(m->n)) return 0x24;
        m->mission_number++;
        m->have_ms = m->ready = m->launched = m->round_count = m->round_rules = 0;
        if (host) {
            for (int i = 0; i < NET_MAX_PLAYERS; i++) m->guest[i].ready = 0;
            change_mission(m);
        } else {
            const unsigned char request[2] = {'M', 'V'};
            m->preview[0] = 0;
            net_send(m->n, 1, 1, request, sizeof request);
        }
        return host ? 0x2e : 0x2f;
    }
    }
    return -1;
}

const char *mps_scenario(const mps *m) { return m ? m->scenario : ""; }
net *mps_net(mps *m) { return m && m->launched ? m->n : NULL; }
const unsigned char *mps_round_gears(const mps *m) { return m && m->launched && m->round_count ? m->round_gears : NULL; }
int mps_round_rules(const mps *m) { return m && m->launched ? m->round_rules : 0; }

void mps_over(mps *m, int outcome, const char *scores, const char *objectives, const char *stats)
{
    if (!m) return;
    const char *title = "Mission Ended", *text = "";
    if (outcome == GROUP_WON || outcome == GROUP_LOST) {
        int lost = outcome == GROUP_LOST;
        const brf_debrief *brf = &m->after[lost];
        title = brf->title[0] ? brf->title : lost ? "Mission Failed" : "Mission Accomplished";
        text = brf->text;
    } else if (outcome == GROUP_TIMEOUT) title = "Time Expired";
    snprintf(m->result_title, sizeof m->result_title, "%s", title);
    snprintf(m->result_objectives, sizeof m->result_objectives, "%s", objectives);
    snprintf(m->result_stats, sizeof m->result_stats, "%s", stats);
    snprintf(m->results, sizeof m->results, "%s%s%s", scores, text[0] ? "\n" : "", text);
}
