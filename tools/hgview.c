/*
 * hgview - fly around a Heavy Gear mission (port preview renderer).
 *   hgview <gamedir> <mission, e.g. m01>          window; WASD/arrows move, mouse drag looks, Q/E down/up, L toggles
 *                                                 the SOFTWARE / 3D look
 *   HGVIEW_SHOT=out.ppm hgview <gamedir> <mission> [x z yaw]   render one frame to a PPM and exit (no window)
 *   The mission's music plays from the game CD's track (wavmap.ini, music/trackNN.wav or a CD image in the game
 *   folder; see audio.h); HGVIEW_MUSIC=0 silences it.
 *   x z yaw: start there instead of the player's start (eye HGVIEW_EYE above the ground, default the Hunter's 416.6)
 */
#include "../src/audio.h"
#include "../src/display.h"
#include "../src/fsutil.h"
#include "../src/hgprj.h"
#include "../src/hud.h"
#include "../src/gearmodel.h"
#include "../src/world.h"
#include "../src/units.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int write_ppm(const char *path, const raster_target *t)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int ok = fprintf(f, "P6\n%d %d\n255\n", t->w, t->h) > 0;
    for (int i = 0; ok && i < t->w * t->h; i++) {
        uint32_t c = t->color[i];
        unsigned char rgb[3] = {(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c};
        ok = fwrite(rgb, 1, sizeof rgb, f) == sizeof rgb;
    }
    return fclose(f) == 0 && ok ? 0 : -1;
}

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: hgview <gamedir> <mission>\n"); return 2; }
    char err[256];
    hg_archive *a = hga_open(argv[1], err, sizeof err);
    if (!a) { fprintf(stderr, "%s\n", err); return 1; }
    /* patch 1.2's files: the game folder's own Patch folder, else the copy shipped with the port */
    if (!hga_has_patch(a)) {
        const char *base = SDL_GetBasePath();
        char p[1200];
        snprintf(p, sizeof p, "%sgamedata/patch12/Patch", base ? base : "");
        if (hga_set_patch_fallback(a, p)) hga_set_patch_fallback(a, "gamedata/patch12/Patch");
    }
    printf("patch 1.2 files: %s\n", hga_has_patch(a) ? "yes" : "no (1.0 data only)");
    world *w = world_load(a, argv[2], err, sizeof err);
    if (!w) { fprintf(stderr, "%s\n", err); hga_close(a); return 1; }
    /* SKYGND.PAR: the game folder's (the sim fopens it there), or patch 1.2's when the port supplies the patch */
    {
        char p[1200];
        int own = !fs_find_ci(argv[1], "Patch", p, sizeof p);
        const char *base = SDL_GetBasePath();
        int ok = -1;
        if (own && !fs_find_ci(argv[1], "SKYGND.PAR", p, sizeof p)) ok = world_set_skygnd(w, p);
        if (ok) { snprintf(p, sizeof p, "%sgamedata/patch12/SKYGND.PAR", base ? base : ""); ok = world_set_skygnd(w, p); }
        if (ok) ok = world_set_skygnd(w, "gamedata/patch12/SKYGND.PAR");
        if (ok && !fs_find_ci(argv[1], "SKYGND.PAR", p, sizeof p)) ok = world_set_skygnd(w, p);
        printf("SKYGND.PAR: %s\n", ok ? "mission not found" : "loaded");
    }
    int no, nm, nt, nmiss;
    world_stats(w, &no, &nm, &nt, &nmiss);
    static units us;
    if (!(getenv("HGVIEW_UNITS") && !strcmp(getenv("HGVIEW_UNITS"), "0"))) {
        units_spawn(&us, w, a, 0);
        for (int i = 0; i < us.n; i++)
            printf("unit %s group %d slot %d%s: %.0f %.0f %.0f heading %.0f, %d parts, stand %.1f\n", us.u[i].gear, us.u[i].group,
                   us.u[i].slot, us.u[i].placed ? "" : " (no start)", us.u[i].s.x, us.u[i].s.y, us.u[i].s.z,
                   us.u[i].s.heading, us.u[i].gm.nparts, us.u[i].gm.stand);
    }
    printf("%s: %d objects, %d models, %d textures (%d missing)\n", argv[2], no, nm, nt, nmiss);
    int sw = 0;
    if (getenv("HGVIEW_LOOK") && !strcmp(getenv("HGVIEW_LOOK"), "software")) {
        sw = world_set_software(w, 1);
        printf("look: %s\n", sw ? "SOFTWARE" : "3D (no luma table)");
    }
    camera cam;
    world_start_camera(w, &cam);
    if (argc >= 6) {
        int f;
        cam.x = (float)atof(argv[3]); cam.z = (float)atof(argv[4]); cam.yaw = (float)atof(argv[5]);
        cam.y = world_ground_height(w, cam.x, cam.z, &f) + (getenv("HGVIEW_EYE") ? (float)atof(getenv("HGVIEW_EYE")) : 416.6f);
        if (getenv("HGVIEW_PITCH")) cam.pitch = (float)atof(getenv("HGVIEW_PITCH"));
        if (getenv("HGVIEW_FOV")) cam.fov = (float)atof(getenv("HGVIEW_FOV"));
    }
    if (!isfinite(cam.x) || !isfinite(cam.y) || !isfinite(cam.z) || !isfinite(cam.yaw) ||
        !isfinite(cam.pitch) || !(cam.fov > 0.0f && cam.fov < 180.0f)) {
        fprintf(stderr, "The camera position and angles must be finite and the field of view must be between 0 and 180 degrees.\n");
        world_free(w);
        hga_close(a);
        return 2;
    }
    /* the player's gear: the shell writes it into USERSTAR (USERGEAR); the viewer has no shell, so it takes
     * HGVIEW_GEAR, else the Hunter. The HUD (HGVIEW_HUD=0 hides it; H toggles it in the window) is that gear's
     * faction's set (its GDF block +0x2c -> +0x613, 0x10020d48) */
    const char *gn = getenv("HGVIEW_GEAR") ? getenv("HGVIEW_GEAR") : "gdhuntea";
    int faction = 0;
    {
        gearmodel gm;
        if (!gearmodel_load(a, gn, &gm)) faction = gm.faction == 1;
    }
    hud *hd = hud_load(a, faction);
    if (hd) {
        gear g;
        if (!gear_load(a, gn, &g)) hud_set_gear(hd, a, &g, 0);
        else fprintf(stderr, "gear %s not found\n", gn);
    }
    int show_hud = !(getenv("HGVIEW_HUD") && !strcmp(getenv("HGVIEW_HUD"), "0"));
    const char *shot = getenv("HGVIEW_SHOT");
    raster_target rt = {0};
    SDL_Window *win = NULL;
    SDL_Renderer *ren = NULL;
    SDL_Texture *tx = NULL;
    int status = 1;
    if (raster_init(&rt, shot ? 640 : 960, shot ? 480 : 600)) {
        fprintf(stderr, "Could not allocate viewer framebuffer.\n");
        goto done;
    }
    if (shot) {
        world_draw(w, &rt, &cam);
        if (show_hud && hd) {
            hud_state hs;
            hud_state_simple(&hs, cam.yaw, 0.0f);
            hud_draw(hd, rt.color, rt.w, rt.h, rt.w * 480 / rt.h, 0, 0, world_palette(w), &hs, NULL);
        }
        status = write_ppm(shot, &rt) ? 1 : 0;
        if (status) fprintf(stderr, "Could not write screenshot %s\n", shot);
        else printf("camera %.0f %.0f %.0f yaw %.0f -> %s\n", cam.x, cam.y, cam.z, cam.yaw, shot);
        goto done;
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); goto done; }
    /* a window by default (a viewer); HGVIEW_FULLSCREEN=1 starts in borderless full screen, Alt+Enter switches */
    int full = getenv("HGVIEW_FULLSCREEN") && strcmp(getenv("HGVIEW_FULLSCREEN"), "0");
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (full) flags |= SDL_WINDOW_FULLSCREEN;
    if (!SDL_CreateWindowAndRenderer("Heavy Gear - hgview", rt.w, rt.h, flags, &win, &ren) ||
        !SDL_SetRenderLogicalPresentation(ren, rt.w, rt.h, SDL_LOGICAL_PRESENTATION_LETTERBOX)) {
        fprintf(stderr, "Could not create viewer window: %s\n", SDL_GetError());
        goto done;
    }
    display_confine_pointer(win);
    if (!(getenv("HGVIEW_MUSIC") && !strcmp(getenv("HGVIEW_MUSIC"), "0")) && !audio_open()) {
        int t = world_music(w);
        if (t > 0) printf("music: track %d %s\n", t, audio_music_track(argv[1], t) ? "not found (see audio.h)" : "playing");
    }
    tx = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, rt.w, rt.h);
    if (!tx || !SDL_SetTextureScaleMode(tx, SDL_SCALEMODE_NEAREST)) {
        fprintf(stderr, "Could not create viewer texture: %s\n", SDL_GetError());
        goto done;
    }
    Uint64 last = SDL_GetTicks();
    for (int run = 1; run;) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (display_handle_event(win, &e)) continue;
            if (e.type == SDL_EVENT_QUIT || (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE)) run = 0;
            if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_H) show_hud = !show_hud;
            if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_L) {
                sw = world_set_software(w, !sw);
                printf("look: %s\n", sw ? "SOFTWARE" : "3D");
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION && (e.motion.state & SDL_BUTTON_LMASK)) {
                cam.yaw += e.motion.xrel * 0.25f;
                cam.pitch -= e.motion.yrel * 0.25f;
                if (cam.pitch > 89) cam.pitch = 89;
                if (cam.pitch < -89) cam.pitch = -89;
            }
        }
        if (!run) break;
        Uint64 now = SDL_GetTicks();
        float dt = (float)(now - last) / 1000.0f, sp = 3000.0f * dt;
        last = now;
        const bool *k = SDL_GetKeyboardState(NULL);
        float fx = SDL_sinf(cam.yaw * 3.14159265f / 180), fz = SDL_cosf(cam.yaw * 3.14159265f / 180);
        if (k[SDL_SCANCODE_LSHIFT]) sp *= 4;
        if (k[SDL_SCANCODE_W] || k[SDL_SCANCODE_UP]) { cam.x += fx * sp; cam.z += fz * sp; }
        if (k[SDL_SCANCODE_S] || k[SDL_SCANCODE_DOWN]) { cam.x -= fx * sp; cam.z -= fz * sp; }
        if (k[SDL_SCANCODE_A]) { cam.x -= fz * sp; cam.z += fx * sp; }
        if (k[SDL_SCANCODE_D]) { cam.x += fz * sp; cam.z -= fx * sp; }
        if (k[SDL_SCANCODE_LEFT]) cam.yaw -= 90 * dt;
        if (k[SDL_SCANCODE_RIGHT]) cam.yaw += 90 * dt;
        if (k[SDL_SCANCODE_Q]) cam.y -= sp;
        if (k[SDL_SCANCODE_E]) cam.y += sp;
        world_set_time(w, (float)SDL_GetTicks() / 1000.0f);
        world_draw(w, &rt, &cam);
        if (show_hud && hd) {
            hud_state hs;
            hud_state_simple(&hs, cam.yaw, 0.0f);
            hs.ret_x = rt.w * 240.0f / rt.h;
            hud_draw(hd, rt.color, rt.w, rt.h, rt.w * 480 / rt.h, 0, 0, world_palette(w), &hs, NULL);
        }
        SDL_UpdateTexture(tx, NULL, rt.color, rt.w * 4);
        SDL_RenderClear(ren);
        SDL_RenderTexture(ren, tx, NULL, NULL);
        SDL_RenderPresent(ren);
    }
    status = 0;

done:
    if (tx) SDL_DestroyTexture(tx);
    if (ren) SDL_DestroyRenderer(ren);
    if (win) SDL_DestroyWindow(win);
    if (!shot) {
        audio_close();
        SDL_Quit();
    }
    raster_free(&rt);
    hud_free(hd);
    world_free(w);
    hga_close(a);
    return status;
}
