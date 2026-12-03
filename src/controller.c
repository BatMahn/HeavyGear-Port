#include "controller.h"

#include <stdlib.h>
#include <string.h>

int controller_option(hg_controller_layout *layout, const char *option)
{
    int *axis;
    const char *value;
    if (!strncmp(option, "rudder-axis=", 12)) { axis = &layout->rudder; value = option + 12; }
    else if (!strncmp(option, "throttle-axis=", 14)) { axis = &layout->throttle; value = option + 14; }
    else return -1;
    char *end;
    long n = strtol(value, &end, 10);
    if (end == value || *end || n < 2 || n > 255) return -1;
    *axis = (int)n;
    return 0;
}

static bool stick_match(SDL_JoystickID id, const hg_stick_profile *profile)
{
    if (!profile || !profile->guid[0] || SDL_IsGamepad(id)) return false;
    char guid[33];
    SDL_GUIDToString(SDL_GetJoystickGUIDForID(id), guid, sizeof guid);
    return !strcmp(guid, profile->guid);
}

static SDL_Joystick *open_stick(SDL_JoystickID id)
{
    SDL_Joystick *stick = SDL_OpenJoystick(id);
    if (stick && SDL_GetNumJoystickAxes(stick) < 2) {
        SDL_CloseJoystick(stick);
        return NULL;
    }
    return stick;
}

SDL_Joystick *controller_open_stick(const hg_stick_profile *profile)
{
    int count = 0;
    SDL_JoystickID *ids = SDL_GetJoysticks(&count);
    SDL_Joystick *stick = NULL;
    for (int i = 0; i < count && !stick; i++)
        if (stick_match(ids[i], profile)) stick = open_stick(ids[i]);
    for (int i = 0; i < count && !stick; i++)
        if (!SDL_IsGamepad(ids[i])) stick = open_stick(ids[i]);
    SDL_free(ids);
    return stick;
}

void controller_open(hg_controller *c)
{
    int n = 0;
    SDL_JoystickID *ids = SDL_GetJoysticks(&n);
    for (int i = 0; i < n && !c->stick; i++)
        if (stick_match(ids[i], c->profile)) {
            c->stick = open_stick(ids[i]);
            if (c->stick) { c->id = ids[i]; c->calibrated = true; }
        }
    for (int i = 0; i < n && !c->id; i++) {
        if (SDL_IsGamepad(ids[i])) {
            c->pad = SDL_OpenGamepad(ids[i]);
            if (!c->pad) continue;
        } else {
            c->stick = open_stick(ids[i]);
            if (!c->stick) continue;
        }
        c->id = ids[i];
        break;
    }
    if (c->stick) {
        c->stick_axes = SDL_GetNumJoystickAxes(c->stick);
        c->stick_buttons = SDL_GetNumJoystickButtons(c->stick);
    }
    SDL_free(ids);
}

void controller_close(hg_controller *c)
{
    if (c->pad) SDL_CloseGamepad(c->pad);
    if (c->stick) SDL_CloseJoystick(c->stick);
    *c = (hg_controller){.profile = c->profile};
}

void controller_rumble(hg_controller *c, Uint16 low, Uint16 high, Uint32 ms)
{
    if (c->pad) SDL_RumbleGamepad(c->pad, low, high, ms);
    else if (c->stick) SDL_RumbleJoystick(c->stick, low, high, ms);
}

static int stick_button(const hg_controller *c, int role)
{
    if (c->calibrated) {
        int chosen = c->profile->button[role];
        if (chosen >= 0 && chosen < c->stick_buttons) return chosen;
        for (int i = 0; i < STICK_BUTTON_COUNT; i++) if (c->profile->button[i] == role) return -1;
    }
    return role <= STICK_NEXT_TARGET && role < c->stick_buttons ? role : -1;
}

SDL_Keycode controller_event(hg_controller *c, const SDL_Event *e, bool menu)
{
    if (e->type == SDL_EVENT_JOYSTICK_REMOVED && e->jdevice.which == c->id) controller_close(c);
    if (c->id && !c->calibrated && e->type == SDL_EVENT_JOYSTICK_ADDED && stick_match(e->jdevice.which, c->profile))
        controller_close(c);
    if (!c->id && (e->type == SDL_EVENT_JOYSTICK_ADDED || e->type == SDL_EVENT_JOYSTICK_REMOVED))
        controller_open(c);
    if (c->pad && e->type == SDL_EVENT_GAMEPAD_AXIS_MOTION && e->gaxis.which == c->id &&
        e->gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) {
        bool down = e->gaxis.value >= 16384, pressed = down && !c->trigger_down;
        c->trigger_down = down;
        if (pressed) return SDLK_SPACE;
    }
    if (c->pad && e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && e->gbutton.which == c->id) {
        switch (e->gbutton.button) {
        case SDL_GAMEPAD_BUTTON_SOUTH: return menu ? SDLK_RETURN : SDLK_SPACE;
        case SDL_GAMEPAD_BUTTON_EAST: return menu ? SDLK_ESCAPE : SDLK_BACKSPACE;
        case SDL_GAMEPAD_BUTTON_WEST: return SDLK_J;
        case SDL_GAMEPAD_BUTTON_NORTH: return SDLK_C;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return SDLK_T;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return SDLK_RETURN;
        case SDL_GAMEPAD_BUTTON_DPAD_UP: return menu ? SDLK_UP : SDLK_EQUALS;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return menu ? SDLK_DOWN : SDLK_MINUS;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return menu ? SDLK_LEFT : SDLK_F8;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return menu ? SDLK_RIGHT : SDLK_Q;
        case SDL_GAMEPAD_BUTTON_LEFT_STICK: return SDLK_W;
        case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return SDLK_KP_5;
        case SDL_GAMEPAD_BUTTON_START: return SDLK_ESCAPE;
        }
    }
    if (c->stick && e->type == SDL_EVENT_JOYSTICK_BUTTON_DOWN && e->jbutton.which == c->id) {
        static const SDL_Keycode key[STICK_BUTTON_COUNT] = {
            SDLK_SPACE, SDLK_RETURN, SDLK_Q, SDLK_T, SDLK_J, SDLK_W, SDLK_BACKSPACE, SDLK_C
        };
        for (int role = 0; role < STICK_BUTTON_COUNT; role++)
            if (e->jbutton.button == stick_button(c, role)) return key[role];
    }
    return SDLK_UNKNOWN;
}

static float apply_deadzone(float v)
{
    const float dead = 0.15f;
    if (SDL_fabsf(v) <= dead) return 0;
    return v < 0 ? (v + dead) / (1 - dead) : (v - dead) / (1 - dead);
}

static float centred_axis(Sint16 value)
{
    return apply_deadzone(value < 0 ? value / 32768.0f : value / 32767.0f);
}

static bool read_stick_axis(const hg_controller *c, int role, int fallback, float *out)
{
    const hg_stick_axis *axis = c->calibrated ? &c->profile->axis[role] : NULL;
    /* A command-line rudder or throttle selection takes precedence over a different saved axis. */
    bool override = role >= STICK_PAN && fallback >= 0;
    if (axis && axis->axis >= 0 && axis->axis < c->stick_axes && (!override || fallback == axis->axis)) {
        int raw = SDL_GetJoystickAxis(c->stick, axis->axis);
        if (role == STICK_THROTTLE) {
            float v = SDL_clamp((raw - axis->low) / (float)(axis->high - axis->low), 0.0f, 1.0f);
            *out = axis->invert ? 1.0f - v : v;
        } else {
            int half = raw < axis->center ? axis->center - axis->low : axis->high - axis->center;
            float v = SDL_clamp((raw - axis->center) / (float)half, -1.0f, 1.0f);
            *out = apply_deadzone(axis->invert ? -v : v);
        }
        return true;
    }
    if (fallback < 0 || fallback >= c->stick_axes) return false;
    Sint16 raw = SDL_GetJoystickAxis(c->stick, fallback);
    if (role == STICK_THROTTLE) *out = (32767 - raw) / 65535.0f;
    else *out = (role == STICK_TILT ? -1 : 1) * centred_axis(raw);
    return true;
}

hg_controller_input controller_read(hg_controller *c, const hg_controller_layout *layout, bool enabled)
{
    hg_controller_input input = {0};
    int fire_button = c->stick ? stick_button(c, STICK_FIRE) : -1;
    bool fire = c->pad ? SDL_GetGamepadButton(c->pad, SDL_GAMEPAD_BUTTON_SOUTH) ||
                         SDL_GetGamepadAxis(c->pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) >= 16384 :
                fire_button >= 0 && SDL_GetJoystickButton(c->stick, fire_button);
    if (!fire || !enabled) c->block_fire = fire;
    if (!enabled) return input;
    input.fire = fire && !c->block_fire;
    if (c->pad) {
        input.turn = centred_axis(SDL_GetGamepadAxis(c->pad, SDL_GAMEPAD_AXIS_LEFTX));
        input.throttle = -centred_axis(SDL_GetGamepadAxis(c->pad, SDL_GAMEPAD_AXIS_LEFTY));
        input.pan = centred_axis(SDL_GetGamepadAxis(c->pad, SDL_GAMEPAD_AXIS_RIGHTX));
        input.tilt = -centred_axis(SDL_GetGamepadAxis(c->pad, SDL_GAMEPAD_AXIS_RIGHTY));
    } else if (c->stick) {
        /* JOYSTICK.MAP: centered X steers, Y gives the torso's absolute tilt. */
        read_stick_axis(c, STICK_TURN, 0, &input.turn);
        input.absolute_tilt = read_stick_axis(c, STICK_TILT, 1, &input.tilt);
        input.absolute_pan = read_stick_axis(c, STICK_PAN, layout ? layout->rudder : -1, &input.pan);
        input.absolute_throttle = read_stick_axis(c, STICK_THROTTLE, layout ? layout->throttle : -1, &input.throttle);
        if (SDL_GetNumJoystickHats(c->stick) > 0) input.hat = SDL_GetJoystickHat(c->stick, 0);
    }
    return input;
}
