#ifndef HG_CONTROLS_SCREEN_H
#define HG_CONTROLS_SCREEN_H

#include "keymap.h"
#include "shell.h"

enum { HG_CONTROL_PROFILES = 32, HG_CONTROL_PROFILE_NAME = 17 };
typedef struct { int start, low, high, direction; } stick_sample;

typedef struct {
    hg_keymap pending;
    hg_action rows[KEY_COUNT * HG_KEY_SLOTS], editing;
    int slots[KEY_COUNT * HG_KEY_SLOTS], row_count;
    int category, device, slot, scan_count;
    SDL_Scancode scans[SDL_SCANCODE_COUNT];
    hg_chord candidate;
    int profile, profile_count, dialog;
    char profiles[HG_CONTROL_PROFILES][HG_CONTROL_PROFILE_NAME];
    char dialog_name[HG_CONTROL_PROFILE_NAME];
    SDL_Joystick *stick;
    int axis_role, axis_count;
    stick_sample samples[STICK_MAX_AXES];
    int button_count, button_choice;
    bool button_down[256];
} controls_screen;

void controls_screen_open(controls_screen *c, shell *s, const char *dir);
void controls_screen_close(controls_screen *c);
void controls_screen_tick(controls_screen *c, shell *s);
/* Return 1 after a successful Accept or a Cancel, 0 while the options screen remains open. */
int controls_screen_mouse(controls_screen *c, shell *s, const char *dir, const char *button, int x, int y);
/* Return -1 when the name field should receive the normal shell text-editing keys. */
int controls_screen_key(controls_screen *c, shell *s, const char *dir, SDL_Scancode scan, SDL_Keymod mod);

#endif
