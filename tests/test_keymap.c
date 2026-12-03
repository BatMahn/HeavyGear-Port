#include "../src/keymap.h"
#include "../src/fsutil.h"

#include <SDL3/SDL.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    hg_keymap map, loaded;
    keymap_defaults(&map);
    for (hg_action action = KEY_NONE + 1; action < KEY_COUNT; action++) {
        for (int slot = 0; slot < HG_KEY_SLOTS; slot++) {
            hg_chord k = map.key[action][slot];
            assert(keymap_allowed(k));
            assert(keymap_conflict(&map, action, slot, k) == KEY_NONE);
        }
    }
    assert(keymap_pressed(&map, SDL_SCANCODE_F8, SDL_KMOD_CTRL) == KEY_NONE);
    assert(keymap_pressed(&map, SDL_SCANCODE_F8, SDL_KMOD_NONE) == KEY_MAP);
    assert(keymap_pressed(&map, SDL_SCANCODE_X, SDL_KMOD_LALT | SDL_KMOD_RCTRL) == KEY_SELF_DESTRUCT);
    assert(keymap_pressed(&map, SDL_SCANCODE_2, SDL_KMOD_RSHIFT) == KEY_ASSIGN_GROUP_2);
    assert(keymap_pressed(&map, SDL_SCANCODE_2, SDL_KMOD_NONE) == KEY_THROTTLE_1);

    hg_chord take = keymap_capture(SDL_SCANCODE_SPACE, SDL_KMOD_LCTRL);
    assert(keymap_conflict(&map, KEY_JUMP, 0, take) == KEY_FIRE);
    assert(!keymap_allowed(keymap_capture(SDL_SCANCODE_RETURN, SDL_KMOD_ALT)));
    assert(!keymap_allowed(keymap_capture(SDL_SCANCODE_ESCAPE, SDL_KMOD_NONE)));
    assert(!keymap_allowed(keymap_capture(SDL_SCANCODE_LSHIFT, SDL_KMOD_NONE)));

    map.key[KEY_FIRE][0] = keymap_capture(SDL_SCANCODE_B, SDL_KMOD_CTRL);
    map.key[KEY_FIRE][1] = keymap_capture(SDL_SCANCODE_F14, SDL_KMOD_NONE);
    map.key[KEY_CYCLE_WEAPON][1] = keymap_capture(SDL_SCANCODE_H, SDL_KMOD_NONE);
    map.key[KEY_JUMP][0] = (hg_chord){0};
    map.autocenter = 1;
    map.rumble = true;
    map.mouse_classic = true;
    snprintf(map.stick.guid, sizeof map.stick.guid, "0300000099000000aabb000000000000");
    map.stick.axis[STICK_TURN] = (hg_stick_axis){2, -18000, 2000, 20000, true};
    map.stick.button[STICK_FIRE] = 5;
    char dir[96], path[128];
    snprintf(dir, sizeof dir, "test_keymap_%llu", (unsigned long long)SDL_GetPerformanceCounter());
    if (!SDL_CreateDirectory(dir)) return 1;
    fs_join(path, sizeof path, dir, "HGCONTROLS.CFG");
    assert(!keymap_write_file(&map, path));
    assert(!keymap_read_file(&loaded, path));
    assert(loaded.autocenter == 1 && loaded.rumble && loaded.mouse_classic);
    assert(!strcmp(loaded.stick.guid, map.stick.guid) && loaded.stick.button[STICK_FIRE] == 5);
    hg_stick_axis a = loaded.stick.axis[STICK_TURN];
    assert(a.axis == 2 && a.low == -18000 && a.center == 2000 && a.high == 20000 && a.invert);
    assert(loaded.stick.axis[STICK_TILT].axis == -1 && loaded.stick.button[STICK_SKATE] == -1);
    assert(keymap_pressed(&loaded, SDL_SCANCODE_J, SDL_KMOD_NONE) == KEY_NONE);
    assert(keymap_pressed(&loaded, SDL_SCANCODE_SPACE, SDL_KMOD_NONE) == KEY_NONE);
    assert(keymap_pressed(&loaded, SDL_SCANCODE_F14, SDL_KMOD_NONE) == KEY_FIRE);
    assert(keymap_pressed(&loaded, SDL_SCANCODE_H, SDL_KMOD_NONE) == KEY_CYCLE_WEAPON);
    assert(keymap_pressed(&loaded, SDL_SCANCODE_B, SDL_KMOD_CTRL | SDL_KMOD_NUM) == KEY_FIRE);
    assert(keymap_pressed(&loaded, SDL_SCANCODE_B, SDL_KMOD_CTRL | SDL_KMOD_SHIFT) == KEY_NONE);
    bool held[SDL_SCANCODE_COUNT] = {[SDL_SCANCODE_B] = true};
    assert(keymap_held(&loaded, KEY_FIRE, held, SDL_KMOD_CTRL));
    assert(!keymap_held(&loaded, KEY_FIRE, held, SDL_KMOD_NONE));
    assert(keymap_gamepad(SDLK_SPACE) == KEY_FIRE);

    /* A broken manual edit is rejected without replacing the loaded map. */
    static const char overlap[] = "FIRE 0 44 0 15\nJUMP 0 44 0 15\n";
    assert(!fs_write_atomic(path, overlap, strlen(overlap)));
    assert(keymap_read_file(&loaded, path) < 0);
    assert(keymap_held(&loaded, KEY_FIRE, held, SDL_KMOD_CTRL));
    assert(!remove(path));
    assert(SDL_RemovePath(dir));
    puts("Keyboard bindings pass.");
    return 0;
}
