#include "controls_screen.h"
#include "fsutil.h"
#include "options.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#else
#include <strings.h>
#endif

#define CATEGORIES "B65ALIST"
#define DEVICES    "B65DLIST"
#define ACTIONS    "B65OLIST"
#define MODIFIERS  "B66MLIST"
#define INPUTS     "B66ILIST"

static const hg_key_category order[] = {KEYS_VIEWS, KEYS_MOVEMENT, KEYS_TARGETING, KEYS_WEAPONS, KEYS_SYSTEMS};
static const char *const categories[] = {"View", "Movement", "Targeting", "Weapons", "Systems"};
static const char *const devices[] = {"Keyboard", "Mouse", "Controller"};
enum { DEVICE_KEYBOARD, DEVICE_MOUSE, DEVICE_CONTROLLER };

enum { DIALOG_NONE, DIALOG_NAME, DIALOG_REPLACE, DIALOG_DELETE, DIALOG_AXIS, DIALOG_BUTTON };
static const char profile_prefix[] = "hgcontrols-";
static const char *const axis_name[] = {"Steer", "Aim up / down", "Rotate torso", "Throttle"};
static const char *const axis_default[] = {"X axis", "Y axis", "Unassigned", "Unassigned"};
static const char *const axis_first[] = {"right", "up", "right", "forward"};
static const char *const button_name[] = {"Fire weapon", "Next weapon", "Target reticle", "Next target",
                                          "Jump jets", "Toggle wheels", "Reverse", "Switch view"};
enum { CONTROLLER_ROWS = STICK_ROLE_COUNT + STICK_BUTTON_COUNT };

static bool profile_name_valid(const char *s)
{
    static const char accepted[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_- ";
    size_t len = strlen(s);
    return len && len < HG_CONTROL_PROFILE_NAME && *s != ' ' && s[len - 1] != ' ' &&
           strspn(s, accepted) == len && strcasecmp(s, "Current");
}

static int profile_sort(const void *a, const void *b)
{
    return strcasecmp(a, b);
}

static void profiles_read(controls_screen *c, shell *s, const char *dir, const char *selected)
{
    c->profile = c->profile_count = 0;
    DIR *dp = opendir(dir);
    if (dp) {
        struct dirent *entry;
        size_t prefix = sizeof profile_prefix - 1;
        while (c->profile_count < HG_CONTROL_PROFILES && (entry = readdir(dp))) {
            const char *file = entry->d_name;
            size_t len = strlen(file);
            if (len <= prefix + 4 || len >= prefix + HG_CONTROL_PROFILE_NAME + 4 ||
                strncasecmp(file, profile_prefix, prefix) || strcasecmp(file + len - 4, ".cfg")) continue;
            char name[HG_CONTROL_PROFILE_NAME];
            memcpy(name, file + prefix, len - prefix - 4);
            name[len - prefix - 4] = 0;
            if (!profile_name_valid(name)) continue;
            bool duplicate = false;
            for (int i = 0; i < c->profile_count; i++) if (!strcasecmp(c->profiles[i], name)) duplicate = true;
            if (duplicate) continue;
            snprintf(c->profiles[c->profile_count++], HG_CONTROL_PROFILE_NAME, "%s", name);
        }
        closedir(dp);
    }
    qsort(c->profiles, (size_t)c->profile_count, sizeof c->profiles[0], profile_sort);
    for (int i = 0; selected && i < c->profile_count; i++)
        if (!strcasecmp(c->profiles[i], selected)) c->profile = i + 1;
    shell_set_spinner(s, "B65CO", c->profile ? c->profiles[c->profile - 1] : "Current");
    shell_disable(s, "B65DELT", !c->profile);
    shell_disable(s, "B65COLT", !c->profile_count);
    shell_disable(s, "B65CORT", !c->profile_count);
}

static bool profile_path(const char *dir, const char *name, char path[2048], bool *found)
{
    char file[sizeof profile_prefix + HG_CONTROL_PROFILE_NAME + 4];
    if (!profile_name_valid(name)) return false;
    snprintf(file, sizeof file, "%s%s.cfg", profile_prefix, name);
    if (strlen(dir) + strlen(file) + 2 > 2048) return false;
    *found = fs_find_ci(dir, file, path, 2048) == 0;
    if (!*found) fs_join(path, 2048, dir, file);
    return true;
}

static void controller_rows(controls_screen *c, shell *s, int selected)
{
    char lines[CONTROLLER_ROWS][64];
    const char *items[CONTROLLER_ROWS];
    for (int i = 0; i < STICK_ROLE_COUNT; i++) {
        int axis = c->pending.stick.axis[i].axis;
        if (axis < 0) snprintf(lines[i], sizeof lines[i], "%s\t\t%s", axis_name[i], axis_default[i]);
        else snprintf(lines[i], sizeof lines[i], "%s\t\tAxis %d", axis_name[i], axis + 1);
        items[i] = lines[i];
    }
    for (int i = 0; i < STICK_BUTTON_COUNT; i++) {
        int row = STICK_ROLE_COUNT + i, button = c->pending.stick.button[i];
        if (button < 0 && i <= STICK_NEXT_TARGET) {
            button = i;
            for (int j = 0; j < STICK_BUTTON_COUNT; j++) if (c->pending.stick.button[j] == i) button = -1;
        }
        if (button < 0) snprintf(lines[row], sizeof lines[row], "%s\t\tUnassigned", button_name[i]);
        else snprintf(lines[row], sizeof lines[row], "%s\t\tButton %d", button_name[i], button + 1);
        items[row] = lines[row];
    }
    shell_list_set(s, ACTIONS, items, CONTROLLER_ROWS, selected);
}

static void action_rows(controls_screen *c, shell *s, hg_action selected, int selected_slot)
{
    shell_disable(s, "B65EDIT", 0);
    if (c->device == DEVICE_MOUSE) {
        const char *items[] = {
            c->pending.mouse_classic ? "Mouse scheme\t\tClassic" : "Mouse scheme\t\tDrag to aim",
            c->pending.mouse_classic ? "Aim torso\t\tMouse motion" : "Aim torso\t\tHold left button",
            c->pending.mouse_classic ? "Fire weapon\t\tLeft button" : "Fire weapon\t\tKeyboard",
            c->pending.mouse_classic ? "Cycle weapon\t\tRight button" : "Cycle weapon\t\tKeyboard"
        };
        shell_list_set(s, ACTIONS, items, sizeof items / sizeof items[0], 0);
        return;
    }
    if (c->device == DEVICE_CONTROLLER) {
        controller_rows(c, s, 0);
        return;
    }
    char lines[KEY_COUNT * HG_KEY_SLOTS][128];
    const char *items[KEY_COUNT * HG_KEY_SLOTS];
    int sel = 0, n = 0;
    for (hg_action action = KEY_NONE + 1; action < KEY_COUNT; action++) {
        if (keymap_category(action) != order[c->category]) continue;
        for (int slot = 0; slot < HG_KEY_SLOTS; slot++) {
            hg_chord chord = c->pending.key[action][slot];
            if (slot && chord.scan == SDL_SCANCODE_UNKNOWN) continue;
            char mods[32], input[48];
            keymap_format_mod(chord.mod, mods, sizeof mods);
            snprintf(input, sizeof input, "%s", keymap_key_name(chord.scan));
            snprintf(lines[n], sizeof lines[n], "%s%s\t%s\t%s", keymap_label(action),
                     slot ? " (alt)" : "", mods, input);
            items[n] = lines[n];
            c->rows[n] = action;
            c->slots[n] = slot;
            if (action == selected && (slot == selected_slot || !slot)) sel = n;
            n++;
        }
    }
    c->row_count = n;
    shell_list_set(s, ACTIONS, items, n, sel);
}

static bool autocenter(const controls_screen *c, const char *dir)
{
    if (c->pending.autocenter >= 0) return c->pending.autocenter;
    hg_sndcfg sound;
    audio_cfg_load(dir, &sound);
    return sound.v[0x64 / 4] != 0;
}

static void device_settings(controls_screen *c, shell *s, const char *dir)
{
    shell_set_spinner(s, "B65AC", autocenter(c, dir) ? "On" : "Off");
    shell_set_spinner(s, "B65FF", c->pending.rumble ? "On" : "Off");
}

void controls_screen_open(controls_screen *c, shell *s, const char *dir)
{
    memset(c, 0, sizeof *c);
    keymap_load(&c->pending, dir);
    shell_list_set(s, CATEGORIES, categories, KEYS_CATEGORY_COUNT, 0);
    shell_list_set(s, DEVICES, devices, sizeof devices / sizeof devices[0], 0);
    profiles_read(c, s, dir, NULL);
    device_settings(c, s, dir);
    action_rows(c, s, KEY_NONE, 0);
}

static void edit_status(controls_screen *c, shell *s)
{
    char status[64];
    hg_action conflict = keymap_conflict(&c->pending, c->editing, c->slot, c->candidate);
    if (!keymap_allowed(c->candidate)) snprintf(status, sizeof status, "This shortcut is reserved.");
    else if (conflict) snprintf(status, sizeof status, "Already assigned to %s.", keymap_label(conflict));
    else snprintf(status, sizeof status, "Press a key or choose an input.");
    shell_tbox_set(s, 1, 122, 308, 523, 328, status);
    shell_disable(s, "B66ACCT", conflict || !keymap_allowed(c->candidate));
}

static void edit_select_slot(controls_screen *c, shell *s, int slot)
{
    c->slot = slot;
    c->candidate = c->pending.key[c->editing][slot];
    shell_list_select(s, MODIFIERS, c->candidate.mod);
    for (int i = 0; i < c->scan_count; i++)
        if (c->scans[i] == c->candidate.scan) { shell_list_select(s, INPUTS, i); break; }
    char header[64];
    snprintf(header, sizeof header, "%s  /  %s (Tab to switch)", keymap_label(c->editing), slot ? "Alternate" : "Primary");
    shell_tbox_set(s, 0, 114, 95, 527, 113, header);
    edit_status(c, s);
}

static void edit_open(controls_screen *c, shell *s, int row)
{
    if (row < 0 || row >= c->row_count || shell_popup(s, "B66UNDER")) return;
    c->editing = c->rows[row];
    char mods[16][32];
    const char *mod_items[16];
    for (unsigned i = 0; i < 16; i++) {
        keymap_format_mod(i, mods[i], sizeof mods[i]);
        mod_items[i] = i ? mods[i] : "None";
    }
    shell_list_set(s, MODIFIERS, mod_items, 16, 0);
    const char *input_items[SDL_SCANCODE_COUNT];
    char names[SDL_SCANCODE_COUNT][48];
    c->scan_count = 0;
    for (int scan = SDL_SCANCODE_UNKNOWN; scan < SDL_SCANCODE_COUNT; scan++) {
        hg_chord chord = keymap_capture(scan, SDL_KMOD_NONE);
        if (!keymap_allowed(chord)) continue;
        int i = c->scan_count++;
        c->scans[i] = scan;
        snprintf(names[i], sizeof names[i], "%s", keymap_key_name(scan));
        input_items[i] = names[i];
    }
    shell_list_set(s, INPUTS, input_items, c->scan_count, 0);
    edit_select_slot(c, s, c->slots[row]);
}

static void edit_close(controls_screen *c, shell *s, bool accept)
{
    if (accept && (!keymap_allowed(c->candidate) ||
                   keymap_conflict(&c->pending, c->editing, c->slot, c->candidate))) return;
    hg_action action = c->editing;
    int slot = c->slot;
    if (accept) c->pending.key[action][slot] = c->candidate;
    c->editing = KEY_NONE;
    shell_popup_close(s);
    shell_disable(s, "B66ACCT", 0);
    if (accept) action_rows(c, s, action, slot);
}

static void pick_list(shell *s, const char *list, int x, int y)
{
    int i = shell_list_pick(s, list, x, y);
    if (i >= 0) shell_list_select(s, list, i);
}

static void profile_status(shell *s, const char *text)
{
    shell_tbox_set(s, 2, 212, 119, 427, 144, text);
}

static void profile_step(controls_screen *c, shell *s, const char *dir, int step)
{
    int next = (c->profile + step + c->profile_count + 1) % (c->profile_count + 1);
    if (next) {
        char path[2048];
        bool found;
        if (!profile_path(dir, c->profiles[next - 1], path, &found) || !found ||
            keymap_read_file(&c->pending, path)) {
            profile_status(s, "Could not load this profile.");
            return;
        }
    } else {
        keymap_load(&c->pending, dir);
    }
    c->profile = next;
    shell_set_spinner(s, "B65CO", next ? c->profiles[next - 1] : "Current");
    shell_disable(s, "B65DELT", !next);
    profile_status(s, NULL);
    device_settings(c, s, dir);
    action_rows(c, s, KEY_NONE, 0);
}

static void profile_name_dialog(controls_screen *c, shell *s)
{
    if (shell_popup(s, "B69UNDER")) return;
    c->dialog = DIALOG_NAME;
    const char *name = c->profile ? c->profiles[c->profile - 1] : "";
    shell_tbox_set(s, 3, 223, 187, 418, 220, "Enter a profile name.");
    shell_edit_set(s, 223, 226, 412, 245, HG_CONTROL_PROFILE_NAME - 1, name);
}

static void profile_confirm(controls_screen *c, shell *s, int dialog, const char *name)
{
    if (shell_popup(s, "B72UNDER")) return;
    c->dialog = dialog;
    snprintf(c->dialog_name, sizeof c->dialog_name, "%s", name);
    char msg[64];
    snprintf(msg, sizeof msg, "%s the profile '%s'?", dialog == DIALOG_DELETE ? "Delete" : "Replace", name);
    shell_box_set(s, 220, 172, 413, 262, msg);
}

void controls_screen_close(controls_screen *c)
{
    if (c->stick) SDL_CloseJoystick(c->stick);
    c->stick = NULL;
}

static void controller_edit_open(controls_screen *c, shell *s, int role)
{
    if (role < 0 || role >= CONTROLLER_ROWS) return;
    c->stick = controller_open_stick(&c->pending.stick);
    if (!c->stick) {
        profile_status(s, "Connect a flight stick to edit its controls.");
        return;
    }
    if (shell_popup(s, "B72UNDER")) { controls_screen_close(c); return; }
    c->axis_role = role;
    if (role >= STICK_ROLE_COUNT) {
        c->dialog = DIALOG_BUTTON;
        c->button_choice = -1;
        c->button_count = SDL_min((int)SDL_arraysize(c->button_down), SDL_GetNumJoystickButtons(c->stick));
        for (int i = 0; i < c->button_count; i++) c->button_down[i] = SDL_GetJoystickButton(c->stick, i);
        char msg[80];
        snprintf(msg, sizeof msg, "%s\nPress a stick button, then press Enter.", button_name[role - STICK_ROLE_COUNT]);
        shell_box_set(s, 220, 172, 413, 262, msg);
        return;
    }
    c->dialog = DIALOG_AXIS;
    c->axis_count = SDL_min(STICK_MAX_AXES, SDL_GetNumJoystickAxes(c->stick));
    for (int i = 0; i < c->axis_count; i++) {
        int value = SDL_GetJoystickAxis(c->stick, i);
        c->samples[i] = (stick_sample){value, value, value, 0};
    }
    char msg[128];
    snprintf(msg, sizeof msg, "%s\nMove %s first, then sweep both limits.\nReturn to %s and press Enter.",
             axis_name[role], axis_first[role], role == STICK_THROTTLE ? "idle" : "center");
    shell_box_set(s, 220, 172, 413, 262, msg);
}

void controls_screen_tick(controls_screen *c, shell *s)
{
    if (!c->stick) return;
    if (!SDL_JoystickConnected(c->stick)) {
        controls_screen_close(c);
        shell_popup_close(s);
        c->dialog = DIALOG_NONE;
        profile_status(s, "Flight stick disconnected.");
        return;
    }
    if (c->dialog == DIALOG_BUTTON) {
        for (int i = 0; i < c->button_count; i++) {
            bool down = SDL_GetJoystickButton(c->stick, i);
            if (down && !c->button_down[i]) {
                c->button_choice = i;
                char msg[80];
                snprintf(msg, sizeof msg, "%s\nButton %d selected. Press Enter.",
                         button_name[c->axis_role - STICK_ROLE_COUNT], i + 1);
                shell_box_set(s, 220, 172, 413, 262, msg);
            }
            c->button_down[i] = down;
        }
        return;
    }
    for (int i = 0; i < c->axis_count; i++) {
        stick_sample *sample = &c->samples[i];
        int value = SDL_GetJoystickAxis(c->stick, i);
        sample->low = SDL_min(sample->low, value);
        sample->high = SDL_max(sample->high, value);
        if (!sample->direction && abs(value - sample->start) >= 4096)
            sample->direction = value > sample->start ? 1 : -1;
    }
}

static hg_stick_profile *profile_for_stick(controls_screen *c)
{
    hg_stick_profile *p = &c->pending.stick;
    char guid[33];
    SDL_GUIDToString(SDL_GetJoystickGUID(c->stick), guid, sizeof guid);
    if (strcmp(guid, p->guid)) {
        for (int i = 0; i < STICK_ROLE_COUNT; i++) p->axis[i].axis = -1;
        for (int i = 0; i < STICK_BUTTON_COUNT; i++) p->button[i] = -1;
        memcpy(p->guid, guid, sizeof guid);
    }
    return p;
}

static void controller_edit_close(controls_screen *c, shell *s, bool accept)
{
    if (accept) {
        controls_screen_tick(c, s);
        if (!c->stick) return;
    }
    const bool button = c->dialog == DIALOG_BUTTON;
    if (accept && button) {
        if (c->button_choice < 0) return;
        hg_stick_profile *p = profile_for_stick(c);
        for (int i = 0; i < STICK_BUTTON_COUNT; i++) if (p->button[i] == c->button_choice) p->button[i] = -1;
        p->button[c->axis_role - STICK_ROLE_COUNT] = c->button_choice;
    } else if (accept) {
        int use = -1, span = 0;
        for (int i = 0; i < c->axis_count; i++) {
            const stick_sample *sample = &c->samples[i];
            int distance = sample->high - sample->low;
            if (!sample->direction || distance <= span) continue;
            use = i;
            span = distance;
        }
        if (use < 0 || span < 8192) {
            shell_box_set(s, 220, 172, 413, 262, "Move the chosen axis to both limits, then press Enter.");
            return;
        }
        const stick_sample *sample = &c->samples[use];
        int role = c->axis_role;
        int center = SDL_GetJoystickAxis(c->stick, use);
        if (role != STICK_THROTTLE && (center - sample->low < 2048 || sample->high - center < 2048)) {
            shell_box_set(s, 220, 172, 413, 262, "Return the axis to its center after sweeping both limits.");
            return;
        }
        profile_for_stick(c)->axis[role] = (hg_stick_axis){use, sample->low, center, sample->high, sample->direction < 0};
    }
    controls_screen_close(c);
    shell_popup_close(s);
    c->dialog = DIALOG_NONE;
    if (accept) {
        controller_rows(c, s, c->axis_role);
        profile_status(s, button ? "Button assigned. Accept to apply." : "Axis calibrated. Accept to apply.");
    }
}

static void profile_write(controls_screen *c, shell *s, const char *dir, const char *name)
{
    char path[2048];
    bool found;
    if (!profile_path(dir, name, path, &found) || keymap_write_file(&c->pending, path)) {
        profile_status(s, "Could not save the profile.");
        return;
    }
    profiles_read(c, s, dir, name);
    profile_status(s, "Profile saved.");
}

static void profile_dialog_close(controls_screen *c, shell *s, const char *dir, bool accept)
{
    int dialog = c->dialog;
    if (dialog == DIALOG_AXIS || dialog == DIALOG_BUTTON) { controller_edit_close(c, s, accept); return; }
    if (accept && dialog == DIALOG_NAME) {
        char name[HG_CONTROL_PROFILE_NAME], path[2048];
        bool found;
        snprintf(name, sizeof name, "%s", shell_edit_text(s));
        if (!profile_path(dir, name, path, &found)) {
            shell_tbox_set(s, 3, 223, 187, 418, 220, "Use letters, digits, spaces, - or _.");
            return;
        }
        if (!found && c->profile_count >= HG_CONTROL_PROFILES) {
            shell_tbox_set(s, 3, 223, 187, 418, 220, "All profile slots are in use.");
            return;
        }
        shell_popup_close(s);
        c->dialog = DIALOG_NONE;
        if (found) profile_confirm(c, s, DIALOG_REPLACE, name);
        else profile_write(c, s, dir, name);
        return;
    }
    shell_popup_close(s);
    c->dialog = DIALOG_NONE;
    if (!accept) return;
    if (dialog == DIALOG_REPLACE) {
        profile_write(c, s, dir, c->dialog_name);
    } else if (dialog == DIALOG_DELETE) {
        char path[2048];
        bool found;
        if (!profile_path(dir, c->dialog_name, path, &found) || !found || remove(path)) {
            profile_status(s, "Could not delete the profile.");
            return;
        }
        profiles_read(c, s, dir, NULL);
        profile_status(s, "Deleted. Bindings are still staged.");
    }
}

int controls_screen_mouse(controls_screen *c, shell *s, const char *dir, const char *button, int x, int y)
{
    const char *b = button ? button : "";
    if (c->dialog) {
        if (!strcmp(b, "B69ACCT") || !strcmp(b, "B72ACCT")) profile_dialog_close(c, s, dir, true);
        if (!strcmp(b, "B69CNCL") || !strcmp(b, "B72ABRT")) profile_dialog_close(c, s, dir, false);
        return 0;
    }
    if (c->editing) {
        if (!strcmp(b, "B66ACCT")) { edit_close(c, s, true); return 0; }
        if (!strcmp(b, "B66CNCL")) { edit_close(c, s, false); return 0; }
        if (!button && x >= 114 && x <= 527 && y >= 95 && y <= 113) {
            edit_select_slot(c, s, 1 - c->slot);
            return 0;
        }
        int old_mod = c->candidate.mod;
        SDL_Scancode old_scan = c->candidate.scan;
        if (!button) {
            pick_list(s, MODIFIERS, x, y);
            pick_list(s, INPUTS, x, y);
        }
        int input = shell_list_selected(s, INPUTS), mod = shell_list_selected(s, MODIFIERS);
        if (input < 0 || input >= c->scan_count || mod < 0) return 0;
        SDL_Scancode scan = c->scans[input];
        if (mod != old_mod || scan != old_scan) {
            c->candidate = keymap_capture(scan, SDL_KMOD_NONE);
            c->candidate.mod = mod;
        }
        edit_status(c, s);
        return 0;
    }
    if (!button) {
        pick_list(s, CATEGORIES, x, y);
        pick_list(s, DEVICES, x, y);
        pick_list(s, ACTIONS, x, y);
    } else if (!strcmp(b, "B65EDIT")) {
        if (c->device == DEVICE_KEYBOARD) edit_open(c, s, shell_list_selected(s, ACTIONS));
        else if (c->device == DEVICE_CONTROLLER) controller_edit_open(c, s, shell_list_selected(s, ACTIONS));
        else if (c->device == DEVICE_MOUSE) {
            c->pending.mouse_classic = !c->pending.mouse_classic;
            action_rows(c, s, KEY_NONE, 0);
        }
    } else if (!strcmp(b, "B65RSTR")) {
        keymap_defaults(&c->pending);
        profile_status(s, "Defaults restored. Accept to apply.");
        device_settings(c, s, dir);
        action_rows(c, s, KEY_NONE, 0);
    } else if (!strcmp(b, "B65FFLT") || !strcmp(b, "B65FFRT")) {
        c->pending.rumble = !c->pending.rumble;
        device_settings(c, s, dir);
    } else if (!strcmp(b, "B65ACLT") || !strcmp(b, "B65ACRT")) {
        c->pending.autocenter = !autocenter(c, dir);
        device_settings(c, s, dir);
    } else if (!strcmp(b, "B65COLT") || !strcmp(b, "B65CORT")) {
        profile_step(c, s, dir, !strcmp(b, "B65COLT") ? -1 : 1);
    } else if (!strcmp(b, "B65SAVE")) {
        profile_name_dialog(c, s);
    } else if (!strcmp(b, "B65DELT") && c->profile) {
        profile_confirm(c, s, DIALOG_DELETE, c->profiles[c->profile - 1]);
    } else if (!strcmp(b, "B65ACCT")) {
        if (!keymap_save(&c->pending, dir)) return 1;
        profile_status(s, "Could not save keyboard bindings.");
    } else if (!strcmp(b, "B65CNCL")) {
        return 1;
    }
    int category = shell_list_selected(s, CATEGORIES), device = shell_list_selected(s, DEVICES);
    if (category >= 0 && device >= 0 && (category != c->category || device != c->device)) {
        c->category = category;
        c->device = device;
        action_rows(c, s, KEY_NONE, 0);
    }
    return 0;
}

int controls_screen_key(controls_screen *c, shell *s, const char *dir, SDL_Scancode scan, SDL_Keymod mod)
{
    if (c->dialog) {
        if (scan == SDL_SCANCODE_ESCAPE || scan == SDL_SCANCODE_RETURN || scan == SDL_SCANCODE_KP_ENTER) {
            profile_dialog_close(c, s, dir, scan != SDL_SCANCODE_ESCAPE);
            return 0;
        }
        return c->dialog == DIALOG_NAME ? -1 : 0;
    }
    if (!c->editing) {
        if (c->device == DEVICE_CONTROLLER && scan == SDL_SCANCODE_DELETE) {
            int role = shell_list_selected(s, ACTIONS);
            if (role >= 0 && role < CONTROLLER_ROWS) {
                if (role < STICK_ROLE_COUNT) c->pending.stick.axis[role].axis = -1;
                else c->pending.stick.button[role - STICK_ROLE_COUNT] = -1;
                controller_rows(c, s, role);
                profile_status(s, "Control reset. Accept to apply.");
            }
        }
        return scan == SDL_SCANCODE_ESCAPE;
    }
    if (scan == SDL_SCANCODE_ESCAPE) {
        edit_close(c, s, false);
    } else if (scan == SDL_SCANCODE_TAB && !(mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_SHIFT | SDL_KMOD_GUI))) {
        edit_select_slot(c, s, 1 - c->slot);
    } else if (!(scan >= SDL_SCANCODE_LCTRL && scan <= SDL_SCANCODE_RGUI) && scan != SDL_SCANCODE_MODE) {
        c->candidate = keymap_capture(scan, mod);
        shell_list_select(s, MODIFIERS, c->candidate.mod);
        for (int i = 0; i < c->scan_count; i++)
            if (c->scans[i] == scan) { shell_list_select(s, INPUTS, i); break; }
        edit_status(c, s);
    }
    return 0;
}
