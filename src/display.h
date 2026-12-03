#ifndef HG_DISPLAY_H
#define HG_DISPLAY_H

#include <SDL3/SDL_events.h>

enum {
    DISPLAY_4_3          = 1u << 0,
    DISPLAY_ORIGINAL_HUD = 1u << 1,
    DISPLAY_AA4          = 1u << 2,
    DISPLAY_VSYNC        = 1u << 3,
    DISPLAY_HEIGHT_MASK  = 7u << 4,
    DISPLAY_VIDEO_MASK   = 7u << 7,
    DISPLAY_SCALE_MASK   = 3u << 10,
    DISPLAY_GPU_MASK     = 3u << 12
};

enum { DISPLAY_RESOLUTION_OPTION = 4, DISPLAY_FMV_OPTION, DISPLAY_SCALE_OPTION,
       DISPLAY_GPU_OPTION, DISPLAY_OPTION_COUNT,
#ifdef _WIN32
       DISPLAY_MENU_COUNT = DISPLAY_OPTION_COUNT
#else
       DISPLAY_MENU_COUNT = DISPLAY_GPU_OPTION
#endif
};

/* Parse a key=value setting. Invalid options leave the previous value intact. */
int display_option(unsigned *settings, const char *option);
int display_height(unsigned settings);
int display_video_filter(unsigned settings);
/* 0 selects automatic scene scaling. */
int display_scene_scale(unsigned settings);
/* NULL selects the platform's automatic GPU backend order. */
const char *display_gpu_driver(unsigned settings);
/* A height of zero selects the drawable's backing pixels. */
void display_render_size(unsigned settings, int pixels_w, int pixels_h, int max_texture,
                         int *width, int *height, int *hud_width);
const char *display_label(int option);
const char *display_choice(unsigned settings, int option);
unsigned display_cycle(unsigned settings, int option, int direction);
unsigned display_load(const char *game_dir);
/* Save the changed fields alongside any existing choices in hgport.cfg. */
int display_save(const char *game_dir, unsigned settings, unsigned changed);

void display_confine_pointer(SDL_Window *win);
/* Handle fullscreen keys and window size changes from the main event loop. */
int display_handle_event(SDL_Window *win, const SDL_Event *event);

#endif
