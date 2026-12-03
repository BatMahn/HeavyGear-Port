#ifndef HG_KEYMAP_H
#define HG_KEYMAP_H

#include "controller.h"

typedef enum {
    KEY_NONE,
    KEY_TURN_LEFT,
    KEY_TURN_RIGHT,
    KEY_STRAFE_LEFT,
    KEY_STRAFE_RIGHT,
    KEY_TILT_UP,
    KEY_TILT_DOWN,
    KEY_PAN_LEFT,
    KEY_PAN_RIGHT,
    KEY_CENTER_TORSO,
    KEY_CENTER_PAN,
    KEY_FEET_TO_TORSO,
    KEY_CROUCH,
    KEY_STAND,
    KEY_SKATE,
    KEY_JUMP,
    KEY_REVERSE,
    KEY_AUTOPILOT,
    KEY_THROTTLE_DOWN,
    KEY_THROTTLE_UP,
    KEY_THROTTLE_0,
    KEY_THROTTLE_1,
    KEY_THROTTLE_2,
    KEY_THROTTLE_3,
    KEY_THROTTLE_4,
    KEY_THROTTLE_5,
    KEY_THROTTLE_6,
    KEY_THROTTLE_7,
    KEY_THROTTLE_8,
    KEY_THROTTLE_9,
    KEY_FIRE,
    KEY_CYCLE_WEAPON,
    KEY_PICKUP_WEAPON,
    KEY_GROUP_MODE,
    KEY_FIRE_GROUP,
    KEY_FIRE_GROUP_1,
    KEY_FIRE_GROUP_2,
    KEY_FIRE_GROUP_3,
    KEY_ASSIGN_GROUP_1,
    KEY_ASSIGN_GROUP_2,
    KEY_ASSIGN_GROUP_3,
    KEY_SELF_DESTRUCT,
    KEY_TARGET_NEXT,
    KEY_TARGET_PREV,
    KEY_ENEMY_NEXT,
    KEY_ENEMY_PREV,
    KEY_ALLY_NEXT,
    KEY_ALLY_PREV,
    KEY_ENEMY_NEAREST,
    KEY_TARGET_RETICLE,
    KEY_NAV_NEXT,
    KEY_NAV_PREV,
    KEY_COCKPIT,
    KEY_MISSILE,
    KEY_HUD,
    KEY_TARGET_DISPLAY,
    KEY_MAP,
    KEY_RADAR_IN,
    KEY_RADAR_OUT,
    KEY_RADAR_MODE,
    KEY_RADAR_RESET,
    KEY_MFD_MAIN,
    KEY_MFD_TARGET,
    KEY_MFD_SPEED,
    KEY_MFD_AUX22,
    KEY_MFD_AUX27,
    KEY_MFD_AUX28,
    KEY_MFD_AUX29,
    KEY_HUD_DEFAULT,
    KEY_HUD_SAVE,
    KEY_HUD_COMPASS,
    KEY_ZOOM_IN,
    KEY_ZOOM_OUT,
    KEY_ZOOM_RESET,
    KEY_LOOK_LEFT,
    KEY_LOOK_RIGHT,
    KEY_LOOK_UP,
    KEY_LOOK_DOWN,
    KEY_INFRARED,
    KEY_LOW_LIGHT,
    KEY_OBJECTIVES,
    KEY_PAUSE,
    KEY_RADIO_MISSION,
    KEY_RADIO_1,
    KEY_RADIO_2,
    KEY_RADIO_3,
    KEY_RADIO_4,
    KEY_RADIO_5,
    KEY_RADIO_6,
    KEY_COUNT
} hg_action;

typedef enum {
    KEYS_MOVEMENT,
    KEYS_WEAPONS,
    KEYS_TARGETING,
    KEYS_VIEWS,
    KEYS_SYSTEMS,
    KEYS_CATEGORY_COUNT
} hg_key_category;

enum { HG_KEY_SLOTS = 2 };

typedef struct {
    SDL_Scancode scan;
    unsigned char mod, mask;
} hg_chord;

typedef struct {
    hg_chord key[KEY_COUNT][HG_KEY_SLOTS];
    int autocenter;  /* -1 inherits the retail hgsnd.cfg value */
    bool rumble;
    bool mouse_classic;
    hg_stick_profile stick;
} hg_keymap;

const char *keymap_label(hg_action action);
hg_key_category keymap_category(hg_action action);
hg_chord keymap_capture(SDL_Scancode scan, SDL_Keymod mod);
void keymap_format(hg_chord chord, char *out, size_t cap);
void keymap_format_mod(unsigned mods, char *out, size_t cap);
const char *keymap_key_name(SDL_Scancode scan);
void keymap_defaults(hg_keymap *map);
void keymap_load(hg_keymap *map, const char *dir);
int keymap_save(const hg_keymap *map, const char *dir);
int keymap_read_file(hg_keymap *map, const char *path);
int keymap_write_file(const hg_keymap *map, const char *path);
bool keymap_allowed(hg_chord chord);
/* Returns the conflicting action, including a second copy in the same action's other slot. */
hg_action keymap_conflict(const hg_keymap *map, hg_action action, int slot, hg_chord chord);
hg_action keymap_pressed(const hg_keymap *map, SDL_Scancode scan, SDL_Keymod mod);
hg_action keymap_gamepad(SDL_Keycode key);
bool keymap_held(const hg_keymap *map, hg_action action, const bool *keys, SDL_Keymod mod);

#endif
