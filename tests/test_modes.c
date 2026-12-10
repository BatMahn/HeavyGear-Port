/* the front end's other modes: the barracks' contents (src/barracks.c) and the option blocks (src/options.c) */
#include "../src/barracks.h"
#include "../src/fsutil.h"
#include "../src/options.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void)
{
    career_char c;
    memset(&c, 0, sizeof c);
    c.type = 2;                 /* a new story game: rank 3, unit 1 (FUN_10110eaa) */
    c.stat[2] = 3; c.stat[7] = 1; c.stat[8] = 2;
    shell_barracks b;
    barracks_build(&c, &b);
    CHECK(b.rank_pic == 0x78, "rank picture %#x", b.rank_pic);
    CHECK(b.nunit == 1 && b.unit[0] == 1 && b.unit_sel == 0, "units %d", b.nunit);
    CHECK(strstr(b.stats, "Name:  Edward Scott\n") && strstr(b.stats, "Rank:  Senior Ranger\n"), "stats %s", b.stats);
    CHECK(!strcmp(b.ai, "<NONE>"), "ai %s", b.ai);
    c.flag[1] = c.flag[0] = 1; c.flag[17] = c.flag[18] = 1; c.aac[0] = 2;
    barracks_build(&c, &b);
    CHECK(!strcmp(b.ai, "Speed Increase 2\nArmor Bonus 2\n"), "ai %s", b.ai);
    CHECK(b.nmedal == 1 && b.medal_pic[0] == 0x8e && b.medal_n[0] == 2, "medals %d", b.nmedal);
    c.type = 1; c.stat[8] = (1 << 10) | (1 << 12); c.stat[7] = 12; c.stat[2] = 11;
    barracks_build(&c, &b);
    CHECK(b.nunit == 2 && b.unit[1] == 12 && b.unit_sel == 1 && b.rank_pic == 0x87, "south units %d", b.nunit);
    CHECK(barracks_award_units(&c) == 0, "the original waits for a Tour victory before awarding transfers");
    c.stat[5] = 1;
    CHECK(barracks_award_units(&c) == 1u << 11, "the first South victory adds Green Hell");
    CHECK(barracks_award_units(&c) == 0, "the same unit is only awarded once");
    c.stat[0] = 13200;
    c.stat[20] = c.stat[5] = 3;
    c.stat[25] = 4 << 12 | 4 << 6 | 2;
    CHECK(barracks_award_units(&c) == ((1u << 13) | (1u << 14) | (1u << 15) | (1u << 16) | (1u << 18)),
          "later South transfers use the unadjusted priority and saved mission history");
    c = (career_char){.type = 0, .stat = {[0] = 8100, [5] = 1, [8] = 1 << 1, [21] = 2, [22] = 3}};
    CHECK(barracks_award_units(&c) == (0x1du | (1u << 6) | (1u << 8)), "North transfers use the Strike record");
    CHECK(!strcmp(barracks_priority_name(0), "C9") && !strcmp(barracks_priority_name(26), "A1"), "priority names");
    career_char pilots[] = {{.type = 0}, {.type = 3}, {.type = 2}};
    career careers = {.c = pilots, .count = 3, .last = {0, 1, 2}};
    career_delete(&careers, 1);
    CHECK(careers.count == 2 && careers.c[1].type == 2 && careers.last[0] == 0 && careers.last[1] == -1 &&
          careers.last[2] == 1, "deleting a multiplayer pilot should preserve the other career selections");
    /* the option blocks round trip */
    options o;
    options_load(&o, "/nonexistent", 0);
    CHECK(options_difficulty(&o) == 0 && options_internal_scale(&o) == 12.0f, "empty difficulty");
    CHECK(o.sel[OPT_PA] && o.sel[OPT_ML] && o.sel[OPT_ST] && o.sel[OPT_TF] && o.sel[OPT_DY],
          "graphics defaults should match a mission started without hgsnd.cfg");
    o.sel[OPT_DI] = 2; o.sel[OPT_UA] = 1; o.sel[OPT_DS] = 4;
    char dir[128];
    snprintf(dir, sizeof dir, "test_modes_%ld_%p", (long)time(NULL), (void *)&o);
#ifdef _WIN32
    if (_mkdir(dir)) return 1;
#else
    if (mkdir(dir, 0700)) return 1;
#endif
    int saved = !options_save(&o, dir);
    CHECK(saved, "saved option blocks");
    if (saved) {
        options p;
        options_load(&p, dir, 0);
        CHECK(p.sel[OPT_DI] == 2 && p.sel[OPT_UA] == 1 && p.sel[OPT_DS] == 4 && p.dif[5] == 2 && p.dif[0] == 1,
              "reload %d %d %d", p.sel[OPT_DI], p.sel[OPT_UA], p.sel[OPT_DS]);
        CHECK(options_internal_scale(&p) == 1.0f, "high difficulty");
        CHECK(p.snd.v[SNDCFG_FX] == 0x10000 && p.snd.v[SNDCFG_VOICE] == 0x10000 &&
              p.snd.v[SNDCFG_MUSIC] == 0x10000, "opening shell options on a fresh install muted the sim");

        /* Simulate the mission writing sound levels after the shell loaded its spinners. */
        hg_sndcfg updated = p.snd;
        updated.v[SNDCFG_MUSIC] = 0x4000;
        updated.v[0x44 / 4] = 5;
        updated.v[0x58 / 4] = 3;
        CHECK(!audio_cfg_save(dir, &updated), "save changed mission settings");
        p.sel[OPT_TF] = 0;
        CHECK(!options_save(&p, dir), "save shell options");
        options_load(&p, dir, 0);
        CHECK(!p.sel[OPT_TF] && p.snd.v[SNDCFG_MUSIC] == 0x4000 && p.snd.v[0x44 / 4] == 5 &&
              p.snd.v[0x58 / 4] == 3, "shell save lost an unrelated mission setting");
    }
    char path[160];
    options net;
    options_load(&net, dir, 1);
    CHECK(!options_unlimited_ammo(&net), "LAN should not inherit single-player unlimited ammo");
    snprintf(path, sizeof path, "%s/hgnet.cfg", dir);
    const uint8_t network_difficulty[0x17] = {[1] = 1, [5] = 1};
    CHECK(!fs_write_atomic(path, network_difficulty, sizeof network_difficulty), "save LAN difficulty");
    options_load(&net, dir, 1);
    CHECK(options_difficulty(&net) == 2 && !options_invulnerable(&net) && !options_unlimited_ammo(&net),
          "LAN applies the original difficulty and invulnerability overrides");
    remove(path);
    snprintf(path, sizeof path, "%s/hgdif.cfg", dir);
    remove(path);
    snprintf(path, sizeof path, "%s/hgsnd.cfg", dir);
    remove(path);
#ifdef _WIN32
    _rmdir(dir);
#else
    rmdir(dir);
#endif
    printf("test_modes: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
