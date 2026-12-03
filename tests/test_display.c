#include "../src/display.h"
#include "../src/escmenu.h"
#include "../src/vidfx.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main(void)
{
    char dir[96], path[128];
    snprintf(dir, sizeof dir, "test_display_%llu", (unsigned long long)SDL_GetPerformanceCounter());
    if (!SDL_CreateDirectory(dir)) return 1;
    snprintf(path, sizeof path, "%s/HGPORT.CFG", dir);
    CHECK(display_height(display_load(dir)) == 1080);
    CHECK(!display_save(dir, DISPLAY_AA4, 0));
    CHECK(display_height(display_load(dir)) == 1080);

    const char original[] = " # Display settings\r\n aspect = 4:3 \r\n hud = original ; comment\n"
                            "aa=2\nvsync=1\nresolution=480\nunknown=on";
    CHECK(SDL_SaveFile(path, original, sizeof original - 1));
    unsigned stored = DISPLAY_4_3 | DISPLAY_ORIGINAL_HUD | DISPLAY_VSYNC;
    unsigned active = display_load(dir);
    CHECK(active == stored);
    CHECK(!display_option(&active, "aspect=auto"));
    CHECK(display_option(&active, "hud=unknown") == -1);
    CHECK(!display_option(&active, "vsync=0"));
    CHECK(active == DISPLAY_ORIGINAL_HUD);

    escmenu_vals vals = {.display = active};
    hud_state hud = {0};
    CHECK(escmenu_pick(ESCMENU_MAIN, 6, &vals) == ESCMENU_OPEN_DISPLAY);
    escmenu_fill(&hud, ESCMENU_DISPLAY, &vals);
    CHECK(hud.nmenu == DISPLAY_MENU_COUNT + 1 && !strcmp(hud.menu[0].vtext, "Auto") && !strcmp(hud.menu[2].vtext, "Off"));
    CHECK(escmenu_pick(ESCMENU_DISPLAY, 3, &vals) == ESCMENU_STEP);
    CHECK(vals.display == (DISPLAY_ORIGINAL_HUD | DISPLAY_AA4));
    escmenu_fill(&hud, ESCMENU_DISPLAY, &vals);
    CHECK(!strcmp(hud.menu[2].vtext, "4x"));
    CHECK(escmenu_pick(ESCMENU_DISPLAY, 0, &vals) == ESCMENU_COMMIT);
    CHECK(!display_save(dir, vals.display, active ^ vals.display));
    CHECK(display_load(dir) == (stored | DISPLAY_AA4));
    CHECK(!display_save(dir, 0, DISPLAY_AA4));
    CHECK(display_load(dir) == stored);
    /* Saving a multivalued choice replaces its full field even with a different CLI override. */
    CHECK(!display_option(&stored, "resolution=960"));
    CHECK(!display_save(dir, stored, DISPLAY_HEIGHT_MASK));
    active = display_load(dir);
    CHECK(display_height(active) == 960);
    CHECK(!display_option(&active, "resolution=480"));
    vals.display = active;
    CHECK(escmenu_pick(ESCMENU_DISPLAY, 5, &vals) == ESCMENU_STEP);
    CHECK(display_height(vals.display) == 720);
    CHECK(!display_save(dir, vals.display, active ^ vals.display));
    CHECK(display_height(display_load(dir)) == 720);
    CHECK(escmenu_adjust(ESCMENU_DISPLAY, -1, &vals) == ESCMENU_STEP && display_height(vals.display) == 480);
    CHECK(escmenu_adjust(ESCMENU_DISPLAY, -1, &vals) == ESCMENU_STEP && display_height(vals.display) == 0);
    CHECK(escmenu_adjust(ESCMENU_DISPLAY, -1, &vals) == ESCMENU_STEP && display_height(vals.display) == 2160);
    int width, height, hud_width;
    unsigned pixels = 0;
    CHECK(!display_option(&pixels, "resolution=2160"));
    display_render_size(pixels, 3840, 2160, 16384, &width, &height, &hud_width);
    CHECK(width == 3840 && height == 2160 && hud_width == 854);
    display_render_size(pixels | DISPLAY_4_3, 3840, 2160, 16384, &width, &height, &hud_width);
    CHECK(width == 2880 && height == 2160 && hud_width == 640);
    display_render_size(pixels, 5040, 2160, 16384, &width, &height, &hud_width);
    CHECK(width == 5040 && height == 2160 && hud_width == 1120);
    CHECK(!display_option(&pixels, "resolution=native"));
    display_render_size(pixels, 2880, 1800, 16384, &width, &height, &hud_width);
    CHECK(width == 2880 && height == 1800 && hud_width == 768);
    display_render_size(pixels, 7680, 4320, 4096, &width, &height, &hud_width);
    CHECK(width <= 4096 && height <= 2880);
    CHECK(!display_option(&pixels, "videos=crt_curved"));
    CHECK(display_video_filter(pixels) == VIDFX_CRT_CURVED);
    CHECK(!display_save(dir, pixels, DISPLAY_VIDEO_MASK));
    CHECK(display_video_filter(display_load(dir)) == VIDFX_CRT_CURVED && display_height(display_load(dir)) == 720);
    escmenu_move(ESCMENU_DISPLAY, 1, &vals);
    CHECK(escmenu_activate(ESCMENU_DISPLAY, &vals) == ESCMENU_STEP && display_video_filter(vals.display) == VIDFX_SMOOTH);
    escmenu_move(ESCMENU_DISPLAY, 1, &vals);
    CHECK(display_scene_scale(vals.display) == 0);
    CHECK(escmenu_activate(ESCMENU_DISPLAY, &vals) == ESCMENU_STEP && display_scene_scale(vals.display) == 100);
    escmenu_move(ESCMENU_DISPLAY, 1, &vals);
#ifdef _WIN32
    CHECK(escmenu_activate(ESCMENU_DISPLAY, &vals) == ESCMENU_STEP);
    CHECK(!strcmp(display_gpu_driver(vals.display), "vulkan"));
    CHECK(escmenu_adjust(ESCMENU_DISPLAY, 1, &vals) == ESCMENU_STEP);
    CHECK(!strcmp(display_gpu_driver(vals.display), "direct3d12"));
    escmenu_move(ESCMENU_DISPLAY, 1, &vals);
#endif
    CHECK(escmenu_activate(ESCMENU_DISPLAY, &vals) == ESCMENU_COMMIT);
    unsigned gpu = display_load(dir);
    CHECK(display_gpu_driver(gpu) == NULL);
    CHECK(!display_option(&gpu, "gpu=dx12"));
    CHECK(display_option(&gpu, "gpu=bad") == -1);
    CHECK(!display_save(dir, gpu, DISPLAY_GPU_MASK));
    gpu = display_load(dir);
    CHECK(!strcmp(display_gpu_driver(gpu), "direct3d12") && display_height(gpu) == 720);
    CHECK(!strcmp(display_choice(gpu, DISPLAY_GPU_OPTION), "DirectX 12"));
    CHECK(display_gpu_driver(display_cycle(gpu, DISPLAY_GPU_OPTION, 1)) == NULL);
    vals.sel = 2;
    escmenu_move(ESCMENU_AUDIO, 1, &vals);
    CHECK(vals.sel == 4 && escmenu_activate(ESCMENU_AUDIO, &vals) == ESCMENU_COMMIT);
    vals.bright = 0x8000;
    CHECK(escmenu_adjust(ESCMENU_BRIGHT, -1, &vals) == ESCMENU_STEP && vals.bright < 0x8000);
    for (int i = 0; i < 10; i++) escmenu_adjust(ESCMENU_BRIGHT, -1, &vals);
    CHECK(vals.bright == 0);
    unsigned char gamma[256];
    escmenu_gamma(8, 0, gamma);
    for (int i = 0; i < 256; i++) CHECK(gamma[i] == i);
    escmenu_gamma(0, 0, gamma);
    CHECK(gamma[0] == 0 && gamma[128] < 128 && gamma[255] == 255);
    escmenu_gamma(15, 0, gamma);
    CHECK(gamma[0] == 0 && gamma[128] > 128 && gamma[255] == 255);
    escmenu_gamma(8, 1, gamma);
    CHECK(gamma[0] == 0 && gamma[128] == 130 && gamma[131] == 130 && gamma[255] == 255);
    CHECK(SDL_RemovePath(path));
    CHECK(SDL_RemovePath(dir));

    printf("test_display: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
