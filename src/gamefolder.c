#include "gamefolder.h"
#include "fsutil.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool has_archive(const char *dir)
{
    char file[1200];
    if (strlen(dir) + 16 >= sizeof file) return false;
    const char *archives[] = {"HEAVYG.MAP", "HEAVYG.PRJ"};
    for (size_t i = 0; i < SDL_arraysize(archives); i++) {
        SDL_PathInfo info;
        if (fs_find_ci(dir, archives[i], file, sizeof file) ||
            !SDL_GetPathInfo(file, &info) || info.type != SDL_PATHTYPE_FILE) return false;
    }
    return true;
}

static char *find_game(const char *dir)
{
    if (!dir || !*dir) return NULL;
    if (has_archive(dir)) return SDL_strdup(dir);
    char folder[1200];
    if (strlen(dir) + 16 >= sizeof folder) return NULL;
    const char *names[] = {"HeavyGear-game", "HeavyGear", "Heavy Gear"};
    for (size_t i = 0; i < SDL_arraysize(names); i++)
        if (!fs_find_ci(dir, names[i], folder, sizeof folder) && has_archive(folder)) return SDL_strdup(folder);
    return NULL;
}

typedef struct {
    SDL_Semaphore *done;
    char *path;
    bool failed;
} folder_selection;

static void SDLCALL folder_selected(void *userdata, const char *const *files, int filter)
{
    (void)filter;
    folder_selection *selection = userdata;
    bool picked = files && files[0] && *files[0];
    if (picked) selection->path = SDL_strdup(files[0]);
    selection->failed = !files || (picked && !selection->path);
    if (selection->failed) fprintf(stderr, "Game folder picker: %s\n", SDL_GetError());
    SDL_SignalSemaphore(selection->done);
}

int gamefolder_select(char **path, bool choose)
{
    *path = NULL;
    char saved[1200] = "";
    char *pref = SDL_GetPrefPath("Heavy Gear Port", "Heavy Gear");
    if (pref && strlen(pref) + sizeof "game-folder" < sizeof saved)
        fs_join(saved, sizeof saved, pref, "game-folder");
    SDL_free(pref);
    char *previous = *saved ? (char *)fs_read_all(saved, NULL) : NULL;
    const char *base = SDL_GetBasePath();
    if (!choose) {
        *path = find_game(previous);
        if (!*path) {
            char *cwd = SDL_GetCurrentDirectory();
            *path = find_game(cwd);
            SDL_free(cwd);
        }
        if (!*path) *path = find_game(base);
        const char *bundle = base ? strstr(base, ".app/Contents/") : NULL;
        if (!*path && bundle) {
            const char *slash = bundle;
            while (slash > base && slash[-1] != '/') slash--;
            if (slash > base && (size_t)(slash - base) < sizeof saved) {
                char parent[1200];
                snprintf(parent, sizeof parent, "%.*s", (int)(slash - base), base);
                *path = find_game(parent);
            }
        }
        if (!*path) *path = find_game(SDL_GetUserFolder(SDL_FOLDER_HOME));
    }
    int result = 0;
    if (!*path) {
        folder_selection selection = {.done = SDL_CreateSemaphore(0)};
        if (!selection.done) { free(previous); return -1; }
        SDL_PathInfo info;
        const char *start = previous && SDL_GetPathInfo(previous, &info) && info.type == SDL_PATHTYPE_DIRECTORY
                            ? previous : NULL;
        for (;;) {
            SDL_ShowOpenFolderDialog(folder_selected, &selection, NULL, start, false);
            while (!SDL_TryWaitSemaphore(selection.done)) {
                SDL_PumpEvents();
                SDL_Delay(10);
            }
            if (!selection.path) {
                result = selection.failed ? -1 : 1;
                if (selection.failed)
                    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Heavy Gear", "Could not open the game folder picker.", NULL);
                break;
            }
            *path = find_game(selection.path);
            SDL_free(selection.path);
            selection.path = NULL;
            if (*path) break;
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Heavy Gear",
                                     "Choose the game folder containing HEAVYG.MAP and HEAVYG.PRJ.", NULL);
        }
        SDL_DestroySemaphore(selection.done);
    }
    /* A CLI path stays a one-off choice. Store the folder used by launches with no path. */
    if (*path && *saved && (!previous || strcmp(*path, previous)))
        if (fs_write_atomic(saved, *path, strlen(*path))) fprintf(stderr, "Could not remember the Heavy Gear folder.\n");
    free(previous);
    return result;
}
