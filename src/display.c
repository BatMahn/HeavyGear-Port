#include "display.h"
#include "fsutil.h"

#include <SDL3/SDL_render.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>

static const char filename[] = "hgport.cfg";

typedef struct {
    const char *key, *label;
    unsigned mask, count;
    const char *value[3], *choice[3];
} display_setting;

enum { HEIGHT_OPTION = 4 };
static const display_setting options[DISPLAY_OPTION_COUNT] = {
    {"aspect", "Mission Aspect", DISPLAY_4_3, 2, {"auto", "4:3"}, {"Auto", "4:3"}},
    {"hud", "HUD Layout", DISPLAY_ORIGINAL_HUD, 2, {"wide", "original"}, {"Wide", "Original"}},
    {"aa", "Antialiasing", DISPLAY_AA4, 2, {"0", "4"}, {"Off", "4x"}},
    {"vsync", "VSync", DISPLAY_VSYNC, 2, {"0", "1"}, {"Off", "On"}},
    [HEIGHT_OPTION] = {"resolution", "Render Resolution", DISPLAY_HEIGHT_MASK, 3,
                       {"480", "720", "960"}, {"480p", "720p", "960p"}}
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
    return 480 + 240 * (int)choice_index(settings, &options[HEIGHT_OPTION]);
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
    unsigned settings = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return settings;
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
        fs_find_ci(game_dir, filename, path, sizeof path)) return 0;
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
