/* Keyboard bindings use SDL scancodes for physical keys and survive keyboard layout changes. */
#include "keymap.h"
#include "fsutil.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { C = 1, S = 2, A = 4, G = 8, CS = C | S, CA = C | A, CSA = C | S | A, ALL_MODS = CSA | G };
#define B(key, mods, mask) {SDL_SCANCODE_##key, mods, mask}

static const struct {
    const char *id, *label;
    hg_key_category category;
    hg_chord key[HG_KEY_SLOTS];
} definitions[KEY_COUNT] = {
    [KEY_TURN_LEFT] = {"TURN_LEFT", "Turn left", KEYS_MOVEMENT, {B(LEFT, 0, CS)}},
    [KEY_TURN_RIGHT] = {"TURN_RIGHT", "Turn right", KEYS_MOVEMENT, {B(RIGHT, 0, CS)}},
    [KEY_STRAFE_LEFT] = {"STRAFE_LEFT", "Step left", KEYS_MOVEMENT, {B(LEFT, S, CS)}},
    [KEY_STRAFE_RIGHT] = {"STRAFE_RIGHT", "Step right", KEYS_MOVEMENT, {B(RIGHT, S, CS)}},
    [KEY_TILT_UP] = {"TILT_UP", "Aim up", KEYS_MOVEMENT, {B(UP, 0, C)}},
    [KEY_TILT_DOWN] = {"TILT_DOWN", "Aim down", KEYS_MOVEMENT, {B(DOWN, 0, C)}},
    [KEY_PAN_LEFT] = {"PAN_LEFT", "Rotate torso left", KEYS_MOVEMENT, {B(COMMA, 0, 0)}},
    [KEY_PAN_RIGHT] = {"PAN_RIGHT", "Rotate torso right", KEYS_MOVEMENT, {B(PERIOD, 0, 0)}},
    [KEY_CENTER_TORSO] = {"CENTER_TORSO", "Center torso", KEYS_MOVEMENT, {B(KP_5, 0, 0)}},
    [KEY_CENTER_PAN] = {"CENTER_PAN", "Center torso rotation", KEYS_MOVEMENT, {B(SLASH, 0, 0)}},
    [KEY_FEET_TO_TORSO] = {"FEET_TO_TORSO", "Align feet to torso", KEYS_MOVEMENT, {B(M, 0, 0)}},
    [KEY_CROUCH] = {"CROUCH", "Crouch", KEYS_MOVEMENT, {B(TAB, 0, 0)}},
    [KEY_STAND] = {"STAND", "Stand", KEYS_MOVEMENT, {B(S, 0, 0)}},
    [KEY_SKATE] = {"SKATE", "Toggle wheels", KEYS_MOVEMENT, {B(W, 0, C)}},
    [KEY_JUMP] = {"JUMP", "Jump jets", KEYS_MOVEMENT, {B(J, 0, C)}},
    [KEY_REVERSE] = {"REVERSE", "Reverse direction", KEYS_MOVEMENT, {B(BACKSPACE, 0, 0), B(GRAVE, 0, C)}},
    [KEY_AUTOPILOT] = {"AUTOPILOT", "Autopilot", KEYS_MOVEMENT, {B(A, 0, C)}},
    [KEY_THROTTLE_DOWN] = {"THROTTLE_DOWN", "Decrease throttle", KEYS_MOVEMENT, {B(MINUS, 0, 0), B(KP_MINUS, 0, 0)}},
    [KEY_THROTTLE_UP] = {"THROTTLE_UP", "Increase throttle", KEYS_MOVEMENT, {B(EQUALS, 0, 0), B(KP_PLUS, 0, 0)}},
    [KEY_THROTTLE_0] = {"THROTTLE_0", "Throttle 0%", KEYS_MOVEMENT, {B(1, 0, CSA)}},
    [KEY_THROTTLE_1] = {"THROTTLE_1", "Throttle 11%", KEYS_MOVEMENT, {B(2, 0, CSA)}},
    [KEY_THROTTLE_2] = {"THROTTLE_2", "Throttle 22%", KEYS_MOVEMENT, {B(3, 0, CSA)}},
    [KEY_THROTTLE_3] = {"THROTTLE_3", "Throttle 33%", KEYS_MOVEMENT, {B(4, 0, CSA)}},
    [KEY_THROTTLE_4] = {"THROTTLE_4", "Throttle 44%", KEYS_MOVEMENT, {B(5, 0, CSA)}},
    [KEY_THROTTLE_5] = {"THROTTLE_5", "Throttle 56%", KEYS_MOVEMENT, {B(6, 0, CSA)}},
    [KEY_THROTTLE_6] = {"THROTTLE_6", "Throttle 67%", KEYS_MOVEMENT, {B(7, 0, CSA)}},
    [KEY_THROTTLE_7] = {"THROTTLE_7", "Throttle 78%", KEYS_MOVEMENT, {B(8, 0, CSA)}},
    [KEY_THROTTLE_8] = {"THROTTLE_8", "Throttle 89%", KEYS_MOVEMENT, {B(9, 0, CSA)}},
    [KEY_THROTTLE_9] = {"THROTTLE_9", "Throttle 100%", KEYS_MOVEMENT, {B(0, 0, CSA)}},
    [KEY_FIRE] = {"FIRE", "Fire weapon", KEYS_WEAPONS, {B(SPACE, 0, 0)}},
    [KEY_CYCLE_WEAPON] = {"CYCLE_WEAPON", "Next weapon", KEYS_WEAPONS, {B(RETURN, 0, A)}},
    [KEY_PICKUP_WEAPON] = {"PICKUP_WEAPON", "Pick up / drop weapon", KEYS_WEAPONS, {B(P, 0, CA)}},
    [KEY_GROUP_MODE] = {"GROUP_MODE", "Toggle group fire", KEYS_WEAPONS, {B(BACKSLASH, 0, 0)}},
    [KEY_FIRE_GROUP] = {"FIRE_GROUP", "Fire current group", KEYS_WEAPONS, {B(SEMICOLON, 0, 0)}},
    [KEY_FIRE_GROUP_1] = {"FIRE_GROUP_1", "Fire group 1", KEYS_WEAPONS, {B(NUMLOCKCLEAR, 0, 0)}},
    [KEY_FIRE_GROUP_2] = {"FIRE_GROUP_2", "Fire group 2", KEYS_WEAPONS, {B(KP_DIVIDE, 0, 0)}},
    [KEY_FIRE_GROUP_3] = {"FIRE_GROUP_3", "Fire group 3", KEYS_WEAPONS, {B(KP_MULTIPLY, 0, 0)}},
    [KEY_ASSIGN_GROUP_1] = {"ASSIGN_GROUP_1", "Assign to group 1", KEYS_WEAPONS, {B(1, S, CSA)}},
    [KEY_ASSIGN_GROUP_2] = {"ASSIGN_GROUP_2", "Assign to group 2", KEYS_WEAPONS, {B(2, S, CSA)}},
    [KEY_ASSIGN_GROUP_3] = {"ASSIGN_GROUP_3", "Assign to group 3", KEYS_WEAPONS, {B(3, S, CSA)}},
    [KEY_SELF_DESTRUCT] = {"SELF_DESTRUCT", "Self-destruct", KEYS_WEAPONS, {B(X, CA, CSA)}},
    [KEY_TARGET_NEXT] = {"TARGET_NEXT", "Next target", KEYS_TARGETING, {B(T, 0, S)}},
    [KEY_TARGET_PREV] = {"TARGET_PREV", "Previous target", KEYS_TARGETING, {B(T, S, S)}},
    [KEY_ENEMY_NEXT] = {"ENEMY_NEXT", "Next enemy", KEYS_TARGETING, {B(Y, 0, S)}},
    [KEY_ENEMY_PREV] = {"ENEMY_PREV", "Previous enemy", KEYS_TARGETING, {B(Y, S, S)}},
    [KEY_ALLY_NEXT] = {"ALLY_NEXT", "Next friendly", KEYS_TARGETING, {B(F, 0, S)}},
    [KEY_ALLY_PREV] = {"ALLY_PREV", "Previous friendly", KEYS_TARGETING, {B(F, S, S)}},
    [KEY_ENEMY_NEAREST] = {"ENEMY_NEAREST", "Nearest enemy", KEYS_TARGETING, {B(E, 0, 0)}},
    [KEY_TARGET_RETICLE] = {"TARGET_RETICLE", "Target under reticle", KEYS_TARGETING, {B(Q, 0, 0)}},
    [KEY_NAV_NEXT] = {"NAV_NEXT", "Next nav point", KEYS_TARGETING, {B(N, 0, S)}},
    [KEY_NAV_PREV] = {"NAV_PREV", "Previous nav point", KEYS_TARGETING, {B(N, S, S)}},
    [KEY_COCKPIT] = {"COCKPIT", "Cockpit / track view", KEYS_VIEWS, {B(C, 0, C)}},
    [KEY_MISSILE] = {"MISSILE", "Ordnance view", KEYS_VIEWS, {B(F10, 0, 0)}},
    [KEY_HUD] = {"HUD", "Toggle HUD", KEYS_VIEWS, {B(F11, 0, C)}},
    [KEY_TARGET_DISPLAY] = {"TARGET_DISPLAY", "Toggle target display", KEYS_VIEWS, {B(F9, 0, C)}},
    [KEY_MAP] = {"MAP", "Satellite map", KEYS_VIEWS, {B(F8, 0, C)}},
    [KEY_RADAR_IN] = {"RADAR_IN", "Zoom radar in", KEYS_VIEWS, {B(X, 0, CSA)}},
    [KEY_RADAR_OUT] = {"RADAR_OUT", "Zoom radar out", KEYS_VIEWS, {B(X, S, CSA)}},
    [KEY_RADAR_MODE] = {"RADAR_MODE", "Next radar mode", KEYS_VIEWS, {B(UNKNOWN, 0, 0)}},
    [KEY_RADAR_RESET] = {"RADAR_RESET", "Reset radar zoom", KEYS_VIEWS, {B(UNKNOWN, 0, 0)}},
    [KEY_MFD_MAIN] = {"MFD_CYCLE", "Cycle display", KEYS_VIEWS, {B(UNKNOWN, 0, 0)}},
    [KEY_MFD_TARGET] = {"MFD_CYCLE_A", "Cycle display A", KEYS_VIEWS, {B(UNKNOWN, 0, 0)}},
    [KEY_MFD_SPEED] = {"MFD_CYCLE_F", "Cycle speed display", KEYS_VIEWS, {B(UNKNOWN, 0, 0)}},
    [KEY_MFD_AUX22] = {"MFD_CYCLE_E", "Cycle display E", KEYS_VIEWS, {B(UNKNOWN, 0, 0)}},
    [KEY_MFD_AUX27] = {"MFD_CYCLE_B", "Cycle display B", KEYS_VIEWS, {B(UNKNOWN, 0, 0)}},
    [KEY_MFD_AUX28] = {"MFD_CYCLE_C", "Cycle display C", KEYS_VIEWS, {B(UNKNOWN, 0, 0)}},
    [KEY_MFD_AUX29] = {"MFD_CYCLE_D", "Cycle display D", KEYS_VIEWS, {B(UNKNOWN, 0, 0)}},
    [KEY_HUD_DEFAULT] = {"MFDS_RESET", "Reset HUD displays", KEYS_VIEWS, {B(UNKNOWN, 0, 0)}},
    [KEY_HUD_SAVE] = {"SAVE_HUD", "Save HUD layout", KEYS_VIEWS, {B(UNKNOWN, 0, 0)}},
    [KEY_HUD_COMPASS] = {"TOGGLE_COMPASS", "Toggle compass", KEYS_VIEWS, {B(UNKNOWN, 0, 0)}},
    [KEY_ZOOM_IN] = {"ZOOM_IN", "Zoom in", KEYS_VIEWS, {B(Z, 0, CS)}},
    [KEY_ZOOM_OUT] = {"ZOOM_OUT", "Zoom out", KEYS_VIEWS, {B(Z, S, CS)}},
    [KEY_ZOOM_RESET] = {"ZOOM_RESET", "Reset zoom", KEYS_VIEWS, {B(Z, C, CS)}},
    [KEY_LOOK_LEFT] = {"LOOK_LEFT", "Look left", KEYS_VIEWS, {B(LEFT, C, CS)}},
    [KEY_LOOK_RIGHT] = {"LOOK_RIGHT", "Look right", KEYS_VIEWS, {B(RIGHT, C, CS)}},
    [KEY_LOOK_UP] = {"LOOK_UP", "Look up", KEYS_VIEWS, {B(UP, C, C)}},
    [KEY_LOOK_DOWN] = {"LOOK_DOWN", "Look down", KEYS_VIEWS, {B(DOWN, C, C)}},
    [KEY_INFRARED] = {"INFRARED", "Infrared", KEYS_VIEWS, {B(I, 0, C)}},
    [KEY_LOW_LIGHT] = {"LOW_LIGHT", "Low-light", KEYS_VIEWS, {B(L, 0, C)}},
    [KEY_OBJECTIVES] = {"OBJECTIVES", "Display objectives", KEYS_SYSTEMS, {B(F12, 0, C)}},
    [KEY_PAUSE] = {"PAUSE", "Pause", KEYS_SYSTEMS, {B(PAUSE, 0, 0), B(P, A, CA)}},
    [KEY_RADIO_MISSION] = {"RADIO_MISSION", "Mission channel", KEYS_SYSTEMS, {B(F1, 0, C)}},
    [KEY_RADIO_1] = {"RADIO_1", "Squad-mate 1 channel", KEYS_SYSTEMS, {B(F2, 0, C)}},
    [KEY_RADIO_2] = {"RADIO_2", "Squad-mate 2 channel", KEYS_SYSTEMS, {B(F3, 0, C)}},
    [KEY_RADIO_3] = {"RADIO_3", "Squad-mate 3 channel", KEYS_SYSTEMS, {B(F4, 0, C)}},
    [KEY_RADIO_4] = {"RADIO_4", "Squad-mate 4 channel", KEYS_SYSTEMS, {B(F5, 0, C)}},
    [KEY_RADIO_5] = {"RADIO_5", "Squad-mate 5 channel", KEYS_SYSTEMS, {B(F6, 0, C)}},
    [KEY_RADIO_6] = {"RADIO_6", "Squad-mate 6 channel", KEYS_SYSTEMS, {B(F7, 0, C)}},
};
#undef B

static unsigned modifiers(SDL_Keymod mod)
{
    return (mod & SDL_KMOD_CTRL ? C : 0) | (mod & SDL_KMOD_SHIFT ? S : 0) |
           (mod & SDL_KMOD_ALT ? A : 0) | (mod & SDL_KMOD_GUI ? G : 0);
}

const char *keymap_label(hg_action action) { return definitions[action].label; }
hg_key_category keymap_category(hg_action action) { return definitions[action].category; }

hg_chord keymap_capture(SDL_Scancode scan, SDL_Keymod mod)
{
    return (hg_chord){scan, modifiers(mod), ALL_MODS};
}

const char *keymap_key_name(SDL_Scancode scan)
{
    if (scan == SDL_SCANCODE_UNKNOWN) return "Unassigned";
    const char *name = SDL_GetKeyName(SDL_GetKeyFromScancode(scan, SDL_KMOD_NONE, false));
    return *name ? name : SDL_GetScancodeName(scan);
}

void keymap_format_mod(unsigned mods, char *out, size_t cap)
{
    snprintf(out, cap, "%s%s%s%s", mods & C ? "Ctrl+" : "", mods & S ? "Shift+" : "",
             mods & A ? "Alt+" : "", mods & G ? "Super+" : "");
    size_t len = strlen(out);
    if (len && out[len - 1] == '+') out[len - 1] = '\0';
}

void keymap_format(hg_chord chord, char *out, size_t cap)
{
    if (chord.scan == SDL_SCANCODE_UNKNOWN) {
        snprintf(out, cap, "Unassigned");
        return;
    }
    char mod[24];
    keymap_format_mod(chord.mod, mod, sizeof mod);
    snprintf(out, cap, "%s%s%s", mod, *mod ? "+" : "", keymap_key_name(chord.scan));
}

void keymap_defaults(hg_keymap *map)
{
    for (int i = 0; i < KEY_COUNT; i++) memcpy(map->key[i], definitions[i].key, sizeof map->key[i]);
    map->autocenter = -1;
    map->rumble = false;
    map->mouse_classic = false;
    map->stick = (hg_stick_profile){0};
    for (int i = 0; i < STICK_ROLE_COUNT; i++) map->stick.axis[i].axis = -1;
    for (int i = 0; i < STICK_BUTTON_COUNT; i++) map->stick.button[i] = -1;
}

bool keymap_allowed(hg_chord chord)
{
    if (chord.scan == SDL_SCANCODE_UNKNOWN) return true;
    if (chord.scan <= 0 || chord.scan >= SDL_SCANCODE_COUNT || (chord.mod & ~chord.mask)
        || (chord.mask & ~ALL_MODS) || !*SDL_GetScancodeName(chord.scan)) return false;
    if (chord.scan == SDL_SCANCODE_ESCAPE || chord.scan == SDL_SCANCODE_H ||
        (chord.scan >= SDL_SCANCODE_LCTRL && chord.scan <= SDL_SCANCODE_RGUI)
        || chord.scan == SDL_SCANCODE_MODE) return false;
    if ((~chord.mask & A || chord.mod & A) &&
        (chord.scan == SDL_SCANCODE_RETURN || chord.scan == SDL_SCANCODE_KP_ENTER)) return false;
    if ((~chord.mask & C || chord.mod & C) &&
        (chord.scan == SDL_SCANCODE_F12 || chord.scan == SDL_SCANCODE_GRAVE || chord.scan == SDL_SCANCODE_L)) return false;
    return true;
}

hg_action keymap_conflict(const hg_keymap *map, hg_action action, int slot, hg_chord chord)
{
    if (chord.scan == SDL_SCANCODE_UNKNOWN) return KEY_NONE;
    for (hg_action i = KEY_NONE + 1; i < KEY_COUNT; i++) {
        for (int j = 0; j < HG_KEY_SLOTS; j++) {
            hg_chord other = map->key[i][j];
            if (i == action && j == slot) continue;
            if (other.scan == chord.scan && !((other.mod ^ chord.mod) & other.mask & chord.mask)) return i;
        }
    }
    return KEY_NONE;
}

hg_action keymap_pressed(const hg_keymap *map, SDL_Scancode scan, SDL_Keymod mod)
{
    if (scan == SDL_SCANCODE_UNKNOWN) return KEY_NONE;
    unsigned mods = modifiers(mod);
    for (hg_action i = KEY_NONE + 1; i < KEY_COUNT; i++)
        for (int j = 0; j < HG_KEY_SLOTS; j++) {
            hg_chord key = map->key[i][j];
            if (key.scan == scan && (mods & key.mask) == key.mod) return i;
        }
    return KEY_NONE;
}

hg_action keymap_gamepad(SDL_Keycode key)
{
    /* controller_event emits semantic defaults, independent of the player's keyboard layout. */
    switch (key) {
    case SDLK_SPACE: return KEY_FIRE;
    case SDLK_BACKSPACE: return KEY_REVERSE;
    case SDLK_J: return KEY_JUMP;
    case SDLK_C: return KEY_COCKPIT;
    case SDLK_T: return KEY_TARGET_NEXT;
    case SDLK_RETURN: return KEY_CYCLE_WEAPON;
    case SDLK_EQUALS: return KEY_THROTTLE_UP;
    case SDLK_MINUS: return KEY_THROTTLE_DOWN;
    case SDLK_F8: return KEY_MAP;
    case SDLK_Q: return KEY_TARGET_RETICLE;
    case SDLK_W: return KEY_SKATE;
    case SDLK_KP_5: return KEY_CENTER_TORSO;
    default: return KEY_NONE;
    }
}

bool keymap_held(const hg_keymap *map, hg_action action, const bool *keys, SDL_Keymod mod)
{
    unsigned mods = modifiers(mod);
    for (int j = 0; j < HG_KEY_SLOTS; j++) {
        hg_chord key = map->key[action][j];
        if (key.scan != SDL_SCANCODE_UNKNOWN && keys[key.scan] && (mods & key.mask) == key.mod) return true;
    }
    return false;
}

static bool keymap_path(const char *dir, char path[2048])
{
    const char *file = "hgcontrols.cfg";
    if (strlen(dir) + strlen(file) + 2 > 2048) return false;
    if (fs_find_ci(dir, file, path, 2048)) fs_join(path, 2048, dir, file);
    return true;
}

void keymap_load(hg_keymap *map, const char *dir)
{
    char path[2048];
    keymap_defaults(map);
    if (keymap_path(dir, path)) keymap_read_file(map, path);
}

int keymap_read_file(hg_keymap *map, const char *path)
{
    char line[128];
    FILE *file = fopen(path, "r");
    if (!file) return -1;
    hg_keymap saved;
    keymap_defaults(&saved);
    while (fgets(line, sizeof line, file)) {
        char id[32], trailing;
        char guid[33];
        if (sscanf(line, "joystick %32s %c", guid, &trailing) == 1 &&
            strlen(guid) == 32 && strspn(guid, "0123456789abcdefABCDEF") == 32) {
            for (int i = 0; i < 32; i++) saved.stick.guid[i] = (char)tolower((unsigned char)guid[i]);
            continue;
        }
        int role, axis, low, center, high, invert;
        int button;
        if (sscanf(line, "joy_button %1d %3d %c", &role, &button, &trailing) == 2) {
            if (role >= 0 && role < STICK_BUTTON_COUNT && button >= 0 && button <= 255)
                saved.stick.button[role] = button;
            continue;
        }
        if (sscanf(line, "joy_axis %1d %3d %6d %6d %6d %1d %c", &role, &axis, &low, &center, &high,
                   &invert, &trailing) == 6) {
            if (role >= 0 && role < STICK_ROLE_COUNT && axis >= 0 && axis < STICK_MAX_AXES &&
                low >= -32768 && high <= 32767 && low < high && center >= low && center <= high &&
                (role == STICK_THROTTLE || (center > low && center < high)) && (invert == 0 || invert == 1))
                saved.stick.axis[role] = (hg_stick_axis){axis, low, center, high, invert};
            continue;
        }
        int slot, scan, mod, mask;
        if (sscanf(line, "%31s %d %c", id, &slot, &trailing) == 2 && (slot == 0 || slot == 1)) {
            if (!strcmp(id, "autocenter")) saved.autocenter = slot;
            if (!strcmp(id, "rumble")) saved.rumble = slot;
            if (!strcmp(id, "mouse_classic")) saved.mouse_classic = slot;
            continue;
        }
        if (sscanf(line, "%31s %d %d %d %d %c", id, &slot, &scan, &mod, &mask, &trailing) != 5 ||
            slot < 0 || slot >= HG_KEY_SLOTS || scan < 0 || scan >= SDL_SCANCODE_COUNT ||
            mod < 0 || mod > ALL_MODS || mask < 0 || mask > ALL_MODS) continue;
        hg_chord chord = {scan, mod, mask};
        if (!keymap_allowed(chord)) continue;
        for (hg_action i = KEY_NONE + 1; i < KEY_COUNT; i++)
            if (!strcmp(definitions[i].id, id)) {
                saved.key[i][slot] = chord;
                break;
            }
    }
    int failed = ferror(file);
    fclose(file);
    if (failed) return -1;
    for (hg_action i = KEY_NONE + 1; i < KEY_COUNT; i++)
        for (int j = 0; j < HG_KEY_SLOTS; j++)
            if (keymap_conflict(&saved, i, j, saved.key[i][j])) {
                fprintf(stderr, "%s: conflicting bindings\n", path);
                return -1;
            }
    *map = saved;
    return 0;
}

int keymap_save(const hg_keymap *map, const char *dir)
{
    char path[2048];
    return keymap_path(dir, path) ? keymap_write_file(map, path) : -1;
}

int keymap_write_file(const hg_keymap *map, const char *path)
{
    char buf[KEY_COUNT * HG_KEY_SLOTS * 64 + 512];
    size_t used = (size_t)snprintf(buf, sizeof buf, "rumble %d\nmouse_classic %d\n", map->rumble, map->mouse_classic);
    if (map->autocenter >= 0)
        used += (size_t)snprintf(buf + used, sizeof buf - used, "autocenter %d\n", map->autocenter);
    if (map->stick.guid[0]) {
        used += (size_t)snprintf(buf + used, sizeof buf - used, "joystick %.32s\n", map->stick.guid);
        for (int i = 0; i < STICK_ROLE_COUNT; i++) {
            const hg_stick_axis *a = &map->stick.axis[i];
            if (a->axis < 0) continue;
            used += (size_t)snprintf(buf + used, sizeof buf - used, "joy_axis %d %d %d %d %d %d\n",
                                     i, a->axis, a->low, a->center, a->high, a->invert);
        }
        for (int i = 0; i < STICK_BUTTON_COUNT; i++)
            if (map->stick.button[i] >= 0)
                used += (size_t)snprintf(buf + used, sizeof buf - used, "joy_button %d %d\n", i, map->stick.button[i]);
    }
    for (hg_action i = KEY_NONE + 1; i < KEY_COUNT; i++) {
        for (int j = 0; j < HG_KEY_SLOTS; j++) {
            hg_chord k = map->key[i][j], d = definitions[i].key[j];
            if (k.scan == d.scan && k.mod == d.mod && k.mask == d.mask) continue;
            int n = snprintf(buf + used, sizeof buf - used, "%s %d %d %u %u\n",
                             definitions[i].id, j, k.scan, k.mod, k.mask);
            if (n < 0 || (size_t)n >= sizeof buf - used) return -1;
            used += (size_t)n;
        }
    }
    return fs_write_atomic(path, buf, used);
}
