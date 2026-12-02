#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <stdio.h>
#include <string.h>

#include "engine.h"

/* Desktop platform port: folder picker uses SDL's native dialog; microphone
 * permission is a no-op on desktop. */
static void SDLCALL desktop_folder_cb(void *userdata, const char *const *filelist, int filter)
{
    (void)userdata;
    (void)filter;
    engine_set_folder(filelist != NULL && filelist[0] != NULL ? filelist[0] : "");
}

static void desktop_request_folder_picker(void)
{
    SDL_ShowOpenFolderDialog(desktop_folder_cb, NULL, NULL, NULL, false);
}

static bool desktop_permission_granted(void)
{
    return true;
}

static bool desktop_request_microphone(unsigned *token)
{
    (void)token;
    return false;
}

static bool desktop_microphone_result_ready(unsigned *token, bool *granted)
{
    (void)token;
    (void)granted;
    return false;
}

static void desktop_window_size(int *width, int *height)
{
    /* Leave the caller's defaults unchanged. */
    (void)width;
    (void)height;
}

static unsigned desktop_window_flags(void)
{
    return SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
}

static bool desktop_supports_browse(void)
{
    return true;
}

static const EnginePlatform g_desktop_platform = {
    desktop_request_folder_picker,
    desktop_permission_granted,
    desktop_request_microphone,
    desktop_microphone_result_ready,
    desktop_window_size,
    desktop_window_flags,
    desktop_supports_browse,
};

/* Desktop entry point: the whole app lives behind the engine API so the
 * Android Activity can drive the exact same code as lifecycle callbacks. */
int main(int argc, char **argv)
{
    bool smoke = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--smoke") == 0) {
            smoke = true;
        } else if (strcmp(argv[i], "--help") == 0) {
            printf("AngelSound - pseudo-voice practice recorder\n"
                   "Usage: AngelSound [--smoke]\n"
                   "  --smoke  run a few frames headlessly and exit (CI)\n");
            return 0;
        }
    }

    engine_set_smoke(smoke);
    engine_set_platform(&g_desktop_platform);
    if (engine_create(1080, 690) != 0) {
        return 1;
    }
    engine_start();
    engine_stop();
    return 0;
}
