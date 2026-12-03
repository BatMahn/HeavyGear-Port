#include "display.h"
#include "fsutil.h"
#include "vidfx.h"

#include <SDL3/SDL_render.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static const char filename[] = "hgport.cfg";

typedef struct {
    const char *key, *label;
    unsigned mask, count;
    const char *value[7], *choice[7];
} display_setting;

enum { DEFAULT_DISPLAY = 3u << 4, MAX_NATIVE_HEIGHT = 2880, MAX_RENDER_PIXELS = 16000000 };
static const display_setting options[DISPLAY_OPTION_COUNT] = {
    {"aspect", "Mission Aspect", DISPLAY_4_3, 2, {"auto", "4:3"}, {"Auto", "4:3"}},
    {"hud", "HUD Layout", DISPLAY_ORIGINAL_HUD, 2, {"wide", "original"}, {"Wide", "Original"}},
    {"aa", "Antialiasing", DISPLAY_AA4, 2, {"0", "4"}, {"Off", "4x"}},
    {"vsync", "VSync", DISPLAY_VSYNC, 2, {"0", "1"}, {"Off", "On"}},
    [DISPLAY_RESOLUTION_OPTION] = {"resolution", "Render Resolution", DISPLAY_HEIGHT_MASK, 7,
                       {"480", "720", "960", "1080", "1440", "2160", "native"},
                       {"480p", "720p", "960p", "1080p", "1440p", "2160p", "Native"}},
    [DISPLAY_FMV_OPTION] = {"videos", "FMV Filter", DISPLAY_VIDEO_MASK, VIDFX_COUNT,
                       {"original", "smooth", "scanlines", "crt", "crt_curved"},
                       {"Original", "Smooth", "Scanlines", "CRT", "Curved CRT"}},
    [DISPLAY_SCALE_OPTION] = {"render-scale", "3D Render Scale", DISPLAY_SCALE_MASK, 4,
                             {"auto", "100", "75", "50"}, {"Auto", "100%", "75%", "50%"}},
    [DISPLAY_GPU_OPTION] = {"gpu", "GPU (Restart)", DISPLAY_GPU_MASK, 3,
                            {"auto", "vulkan", "dx12"}, {"Auto", "Vulkan", "DirectX 12"}}
};

static unsigned step(const display_setting *setting)
{
    return setting->mask & (0u - setting->mask);
}

static unsigned choice_index(unsigned settings, const display_setting *setting)
{
    unsigned index = (settings & setting->mask) / step(setting);
    return index < setting->count ? index : 0;
}

int display_height(unsigned settings)
{
    static const int heights[] = {480, 720, 960, 1080, 1440, 2160, 0};
    return heights[choice_index(settings, &options[DISPLAY_RESOLUTION_OPTION])];
}

int display_video_filter(unsigned settings)
{
    return (int)choice_index(settings, &options[DISPLAY_FMV_OPTION]);
}

int display_scene_scale(unsigned settings)
{
    static const int percents[] = {0, 100, 75, 50};
    return percents[choice_index(settings, &options[DISPLAY_SCALE_OPTION])];
}

const char *display_gpu_driver(unsigned settings)
{
    static const char *const drivers[] = {NULL, "vulkan", "direct3d12"};
    return drivers[choice_index(settings, &options[DISPLAY_GPU_OPTION])];
}

void display_render_size(unsigned settings, int pixels_w, int pixels_h, int max_texture,
                         int *width, int *height, int *hud_width)
{
    double aspect = 4.0 / 3;
    if (!(settings & DISPLAY_4_3) && pixels_w > 0 && pixels_h > 0) {
        aspect = SDL_clamp((double)pixels_w / pixels_h, aspect, 4.0);
    }
    int lines = display_height(settings);
    if (!lines) lines = SDL_clamp(pixels_h, 480, MAX_NATIVE_HEIGHT);
    int limit = (int)sqrt(MAX_RENDER_PIXELS / aspect);
    if (max_texture > 0) limit = SDL_min(limit, (int)(max_texture / aspect));
    *height = SDL_max(1, SDL_min(lines, limit));
    *width = (int)(aspect * *height + 0.5);
    /* Keep the centre of the 4:3 HUD on a pixel boundary in its own coordinate system. */
    *hud_width = 2 * (int)(aspect * 240 + 0.5);
}

const char *display_label(int option) { return options[option].label; }

const char *display_choice(unsigned settings, int option)
{
    return options[option].choice[choice_index(settings, &options[option])];
}

unsigned display_cycle(unsigned settings, int option, int direction)
{
    const display_setting *setting = &options[option];
    unsigned delta = direction < 0 ? setting->count - 1 : 1;
    unsigned index = (choice_index(settings, setting) + delta) % setting->count;
    return (settings & ~setting->mask) | index * step(setting);
}

static int read_option(unsigned *settings, const char *key, size_t len, const char *value)
{
    for (int i = 0; i < DISPLAY_OPTION_COUNT; i++) {
        const display_setting *setting = &options[i];
        if (strlen(setting->key) != len || strncmp(setting->key, key, len)) continue;
        for (unsigned j = 0; j < setting->count; j++) {
            if (strcmp(value, setting->value[j])) continue;
            *settings = (*settings & ~setting->mask) | j * step(setting);
            return 0;
        }
        return -1;
    }
    return -1;
}

int display_option(unsigned *settings, const char *option)
{
    const char *equal = strchr(option, '=');
    return equal ? read_option(settings, option, (size_t)(equal - option), equal + 1) : -1;
}

static char *trim(char *s)
{
    while (isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
    return s;
}

static unsigned read_config(const char *path)
{
    unsigned settings = DEFAULT_DISPLAY;
    FILE *f = fopen(path, "rb");
    if (!f) return DEFAULT_DISPLAY;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        if (!strchr(line, '\n') && !feof(f)) {
            int c;
            while ((c = fgetc(f)) != '\n' && c != EOF) {}
            continue;
        }
        char *comment = strpbrk(line, "#;");
        if (comment) *comment = '\0';
        char *equal = strchr(line, '=');
        if (!equal) continue;
        *equal = '\0';
        char *key = trim(line);
        read_option(&settings, key, strlen(key), trim(equal + 1));
    }
    fclose(f);
    return settings;
}

unsigned display_load(const char *game_dir)
{
    char path[1200];
    if (strlen(game_dir) + sizeof filename + 1 >= sizeof path ||
        fs_find_ci(game_dir, filename, path, sizeof path)) return DEFAULT_DISPLAY;
    return read_config(path);
}

int display_save(const char *game_dir, unsigned settings, unsigned changed)
{
    if (!changed) return 0;
    char path[1200];
    if (strlen(game_dir) + sizeof filename + 1 >= sizeof path) return -1;
    if (fs_find_ci(game_dir, filename, path, sizeof path)) fs_join(path, sizeof path, game_dir, filename);
    unsigned saved = read_config(path);

    char data[128];
    int size = 0;
    for (int i = 0; i < DISPLAY_OPTION_COUNT; i++) {
        const display_setting *setting = &options[i];
        unsigned index = choice_index(changed & setting->mask ? settings : saved, setting);
        int len = snprintf(data + size, sizeof data - (size_t)size, "%s=%s\n", setting->key, setting->value[index]);
        if (len < 0 || len >= (int)sizeof data - size) return -1;
        size += len;
    }
    return fs_write_atomic(path, data, (size_t)size);
}

/* Keep the fullscreen pointer inside the active picture, in window coordinates. */
void display_confine_pointer(SDL_Window *win)
{
    SDL_Renderer *ren = SDL_GetRenderer(win);
    int ww, wh, pw, ph;
    SDL_FRect r;
    if (!(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) || !ren || !SDL_GetRenderLogicalPresentationRect(ren, &r) ||
        !SDL_GetWindowSize(win, &ww, &wh) || !SDL_GetRenderOutputSize(ren, &pw, &ph) || pw <= 0 || ph <= 0) {
        SDL_SetWindowMouseRect(win, NULL);
        return;
    }
    float sx = (float)ww / (float)pw, sy = (float)wh / (float)ph;
    SDL_Rect bounds = {(int)(r.x * sx + 0.5f), (int)(r.y * sy + 0.5f), (int)(r.w * sx), (int)(r.h * sy)};
    SDL_SetWindowMouseRect(win, &bounds);
}

int display_handle_event(SDL_Window *win, const SDL_Event *event)
{
    if (event->type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN || event->type == SDL_EVENT_WINDOW_LEAVE_FULLSCREEN ||
        event->type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED || event->type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED)
        display_confine_pointer(win);
    if (event->type != SDL_EVENT_KEY_DOWN || !(event->key.mod & SDL_KMOD_ALT) ||
        (event->key.key != SDLK_RETURN && event->key.key != SDLK_KP_ENTER)) return 0;
    if (!event->key.repeat) {
        int fullscreen = (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) != 0;
        SDL_SetWindowFullscreenMode(win, NULL);
        if (!SDL_SetWindowFullscreen(win, !fullscreen)) fprintf(stderr, "Fullscreen: %s\n", SDL_GetError());
    }
    return 1;
}
