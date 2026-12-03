#ifndef HG_CONTROLLER_H
#define HG_CONTROLLER_H

#include <SDL3/SDL.h>

enum { STICK_TURN, STICK_TILT, STICK_PAN, STICK_THROTTLE, STICK_ROLE_COUNT };
enum { STICK_MAX_AXES = 256 };
enum { STICK_FIRE, STICK_NEXT_WEAPON, STICK_RETICLE, STICK_NEXT_TARGET, STICK_JUMP, STICK_SKATE,
       STICK_REVERSE, STICK_VIEW, STICK_BUTTON_COUNT };

typedef struct {
    int axis, low, center, high;
    bool invert;
} hg_stick_axis;

typedef struct {
    char guid[33];
    hg_stick_axis axis[STICK_ROLE_COUNT];
    int button[STICK_BUTTON_COUNT];
} hg_stick_profile;

typedef struct {
    SDL_Gamepad *pad;
    SDL_Joystick *stick;
    SDL_JoystickID id;
    int stick_axes, stick_buttons;
    const hg_stick_profile *profile;
    bool calibrated;
    bool trigger_down, block_fire;
} hg_controller;

typedef struct {
    int rudder, throttle;   /* zero-based SDL joystick axes, -1 when not assigned */
} hg_controller_layout;

typedef struct {
    float turn, pan, tilt, throttle;
    Uint8 hat;
    bool absolute_pan, absolute_tilt, absolute_throttle, fire;
} hg_controller_input;

int controller_option(hg_controller_layout *layout, const char *option);
SDL_Joystick *controller_open_stick(const hg_stick_profile *profile);
void controller_open(hg_controller *c);
void controller_close(hg_controller *c);
void controller_rumble(hg_controller *c, Uint16 low, Uint16 high, Uint32 ms);
SDL_Keycode controller_event(hg_controller *c, const SDL_Event *e, bool menu);
hg_controller_input controller_read(hg_controller *c, const hg_controller_layout *layout, bool enabled);

#endif
