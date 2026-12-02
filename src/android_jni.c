#if defined(__ANDROID__)

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <jni.h>

#include "android_storage.h"
#include "engine.h"
#include "platform_port.h"

/* SDLActivity starts this on its SDL thread.  Java owns when the engine is
 * paused/resumed/stopped through the JNI hooks below; this function only keeps
 * the frame loop alive until Java asks it to stop. */
int SDL_main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    if (engine_create(0, 0) != 0) {
        return 1;
    }
    engine_start();
    engine_stop();
    return 0;
}

static void port_request_folder_picker(void)
{
    android_storage_show_picker();
}

static bool port_permission_granted(void)
{
    return android_permission_granted();
}

static bool port_request_microphone(unsigned *token)
{
    if (!android_request_microphone()) {
        return false;
    }
    *token = android_microphone_request_id();
    return true;
}

static bool port_microphone_result_ready(unsigned *token, bool *granted)
{
    return android_microphone_result_ready(token, granted);
}

/* SDLActivity already receives the real display metrics.  Android must NOT
 * request SDL_WINDOW_RESIZABLE: SDL3 then asks for SCREEN_ORIENTATION_FULL_USER
 * and overrides the manifest's landscape lock. */
static void port_window_size(int *width, int *height)
{
    SDL_DisplayID display = SDL_GetPrimaryDisplay();
    const SDL_DisplayMode *mode =
        display != 0 ? SDL_GetCurrentDisplayMode(display) : NULL;
    if (mode != NULL) {
        *width = mode->w;
        *height = mode->h;
    }
}

static unsigned port_window_flags(void)
{
    return SDL_WINDOW_HIGH_PIXEL_DENSITY;
}

static bool port_supports_browse(void)
{
    return false;
}

static const EnginePlatform g_android_platform = {
    port_request_folder_picker,
    port_permission_granted,
    port_request_microphone,
    port_microphone_result_ready,
    port_window_size,
    port_window_flags,
    port_supports_browse,
};

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *reserved)
{
    (void)reserved;
    JNIEnv *env = NULL;
    if ((*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6) != JNI_OK) {
        return JNI_ERR;
    }
    engine_set_platform(&g_android_platform);
    return JNI_VERSION_1_6;
}

JNIEXPORT void JNICALL
Java_moe_aimo_angelsound_AngelSoundActivity_nativeSetFolder(JNIEnv *env, jclass clazz,
                                                             jstring folder)
{
    (void)clazz;
    const char *chars = folder != NULL ? (*env)->GetStringUTFChars(env, folder, NULL) : NULL;
    if (chars != NULL) {
        engine_set_folder(chars);
        (*env)->ReleaseStringUTFChars(env, folder, chars);
    }
}

JNIEXPORT void JNICALL
Java_moe_aimo_angelsound_AngelSoundActivity_nativeStop(JNIEnv *env, jclass clazz)
{
    (void)env;
    (void)clazz;
    engine_request_stop();
}

#endif /* __ANDROID__ */
