#if defined(__ANDROID__)

#include "android_storage.h"

#include <SDL3/SDL.h>
#include <jni.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static jclass g_cls;
static jmethodID g_pick;
static jmethodID g_list;
static jmethodID g_exists;
static jmethodID g_read;
static jmethodID g_write;
static jmethodID g_delete;
static jmethodID g_is_mic_granted;


typedef struct {
    JNIEnv *env;
    jobject activity;
    bool ready;
} JniCall;

static bool jni_ready(JNIEnv *env, jobject activity, JniCall *call)
{
    call->env = env;
    call->activity = activity;
    call->ready = false;

    if (env == NULL || activity == NULL) {
        SDL_SetError("no Android JNI environment/activity");
        return false;
    }
    if (g_cls == NULL) {
        jclass local = (*env)->GetObjectClass(env, activity);
        if (local == NULL) {
            return false;
        }
        g_cls = (jclass)(*env)->NewGlobalRef(env, local);
        (*env)->DeleteLocalRef(env, local);
    }
    if (g_list == NULL) {
        g_pick = (*env)->GetMethodID(env, g_cls, "pickFolder", "()V");
        g_list = (*env)->GetMethodID(env, g_cls, "listWavs",
                                     "(Ljava/lang/String;)[Ljava/lang/String;");
        g_exists = (*env)->GetMethodID(env, g_cls, "exists",
                                       "(Ljava/lang/String;Ljava/lang/String;)Z");
        g_read = (*env)->GetMethodID(env, g_cls, "readToCache",
                                     "(Ljava/lang/String;Ljava/lang/String;"
                                     "Ljava/lang/String;)Z");
        g_write = (*env)->GetMethodID(env, g_cls, "writeFromCache",
                                      "(Ljava/lang/String;Ljava/lang/String;"
                                      "Ljava/lang/String;)Z");
        g_delete = (*env)->GetMethodID(env, g_cls, "deleteDoc",
                                       "(Ljava/lang/String;Ljava/lang/String;)Z");
        g_is_mic_granted = (*env)->GetMethodID(env, g_cls, "isMicGranted", "()Z");
    }
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionDescribe(env);
        (*env)->ExceptionClear(env);
        return false;
    }
    call->ready = g_pick != NULL && g_list != NULL && g_exists != NULL && g_read != NULL &&
                  g_write != NULL && g_delete != NULL && g_is_mic_granted != NULL;
    return call->ready;
}

static bool jni_begin(JniCall *call)
{
    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jobject activity = (jobject)SDL_GetAndroidActivity();
    return jni_ready(env, activity, call);
}

static void jni_end(JniCall *call)
{
    if (call->env != NULL && call->activity != NULL) {
        (*call->env)->DeleteLocalRef(call->env, call->activity);
    }
    call->activity = NULL;
}

static bool check_exception(JNIEnv *env, const char *where)
{
    if ((*env)->ExceptionCheck(env)) {
        SDL_Log("JNI exception in %s", where);
        (*env)->ExceptionDescribe(env);
        (*env)->ExceptionClear(env);
        return true;
    }
    return false;
}

static jstring make_string(JNIEnv *env, const char *text)
{
    return (*env)->NewStringUTF(env, text != NULL ? text : "");
}

/* Java calls the native push exports below directly.  They queue an owned
 * copy because JNI stringRefs are only valid for the duration of the call. */
static SDL_Mutex *g_queue_lock;
static char *g_queued_folder;
static bool g_queued_mic;
static bool g_queued_mic_value;

void android_storage_queue_folder(const char *uri)
{
    char *copy = NULL;
    if (uri != NULL && *uri != '\0') {
        size_t len = strlen(uri);
        copy = malloc(len + 1);
        if (copy != NULL) {
            memcpy(copy, uri, len + 1);
        }
    }
    if (g_queue_lock == NULL) {
        g_queue_lock = SDL_CreateMutex();
    }
    if (g_queue_lock != NULL) {
        SDL_LockMutex(g_queue_lock);
    }
    free(g_queued_folder);
    g_queued_folder = copy;
    if (g_queue_lock != NULL) {
        SDL_UnlockMutex(g_queue_lock);
    }
}

void android_storage_show_picker(void)
{
    JniCall call;
    if (!jni_begin(&call)) {
        return;
    }
    (*call.env)->CallVoidMethod(call.env, call.activity, g_pick);
    check_exception(call.env, "pickFolder");
    jni_end(&call);
}

bool android_storage_take_pending_folder(char **out)
{
    *out = NULL;
    if (g_queue_lock == NULL) {
        return false;
    }
    SDL_LockMutex(g_queue_lock);
    *out = g_queued_folder;
    g_queued_folder = NULL;
    SDL_UnlockMutex(g_queue_lock);
    return *out != NULL;
}

void android_storage_queue_microphone(bool granted)
{
    if (g_queue_lock == NULL) {
        g_queue_lock = SDL_CreateMutex();
    }
    if (g_queue_lock != NULL) {
        SDL_LockMutex(g_queue_lock);
    }
    g_queued_mic = true;
    g_queued_mic_value = granted;
    if (g_queue_lock != NULL) {
        SDL_UnlockMutex(g_queue_lock);
    }
}

bool android_storage_take_microphone_result(bool *granted)
{
    if (g_queue_lock == NULL) {
        return false;
    }
    SDL_LockMutex(g_queue_lock);
    bool ready = g_queued_mic;
    if (ready) {
        *granted = g_queued_mic_value;
        g_queued_mic = false;
    }
    SDL_UnlockMutex(g_queue_lock);
    return ready;
}

bool android_storage_list(const char *uri, char ***names, int *count)
{
    *names = NULL;
    *count = 0;
    JniCall call;
    if (!jni_begin(&call)) {
        return false;
    }
    JNIEnv *env = call.env;
    jstring juri = make_string(env, uri);
    jobjectArray array =
        (jobjectArray)(*env)->CallObjectMethod(env, call.activity, g_list, juri);
    (*env)->DeleteLocalRef(env, juri);
    if (check_exception(env, "listWavs") || array == NULL) {
        jni_end(&call);
        return false;
    }
    jsize len = (*env)->GetArrayLength(env, array);
    char **out = len > 0 ? calloc((size_t)len, sizeof(char *)) : NULL;
    if (len > 0 && out == NULL) {
        (*env)->DeleteLocalRef(env, array);
        jni_end(&call);
        SDL_SetError("out of memory listing SAF folder");
        return false;
    }
    for (jsize i = 0; i < len; i++) {
        jstring item = (jstring)(*env)->GetObjectArrayElement(env, array, i);
        const char *chars =
            item != NULL ? (*env)->GetStringUTFChars(env, item, NULL) : NULL;
        if (chars != NULL) {
            size_t n = strlen(chars);
            out[i] = malloc(n + 1);
            if (out[i] != NULL) {
                memcpy(out[i], chars, n + 1);
            }
            (*env)->ReleaseStringUTFChars(env, item, chars);
        }
        if (item != NULL) {
            (*env)->DeleteLocalRef(env, item);
        }
        if (out[i] == NULL) {
            for (jsize k = 0; k < i; k++) {
                free(out[k]);
            }
            free(out);
            (*env)->DeleteLocalRef(env, array);
            jni_end(&call);
            SDL_SetError("out of memory copying SAF names");
            return false;
        }
    }
    (*env)->DeleteLocalRef(env, array);
    jni_end(&call);
    *names = out;
    *count = (int)len;
    return true;
}

static bool call_two_strings(const char *uri, const char *name, jmethodID method,
                             const char *what)
{
    JniCall call;
    if (!jni_begin(&call)) {
        return false;
    }
    JNIEnv *env = call.env;
    jstring juri = make_string(env, uri);
    jstring jname = make_string(env, name);
    jboolean ok =
        (*env)->CallBooleanMethod(env, call.activity, method, juri, jname);
    (*env)->DeleteLocalRef(env, juri);
    (*env)->DeleteLocalRef(env, jname);
    bool good = !check_exception(env, what) && ok == JNI_TRUE;
    jni_end(&call);
    return good;
}

bool android_storage_exists(const char *uri, const char *name)
{
    JniCall call;
    if (!jni_begin(&call)) {
        return false;
    }
    jni_end(&call);
    return call_two_strings(uri, name, g_exists, "exists");
}

bool android_storage_delete(const char *uri, const char *name)
{
    JniCall call;
    if (!jni_begin(&call)) {
        return false;
    }
    jni_end(&call);
    return call_two_strings(uri, name, g_delete, "deleteDoc");
}

static bool call_three_strings(const char *uri, const char *name, const char *path,
                               jmethodID method, const char *what)
{
    JniCall call;
    if (!jni_begin(&call)) {
        return false;
    }
    JNIEnv *env = call.env;
    jstring juri = make_string(env, uri);
    jstring jname = make_string(env, name);
    jstring jpath = make_string(env, path);
    jboolean ok =
        (*env)->CallBooleanMethod(env, call.activity, method, juri, jname, jpath);
    (*env)->DeleteLocalRef(env, juri);
    (*env)->DeleteLocalRef(env, jname);
    (*env)->DeleteLocalRef(env, jpath);
    bool good = !check_exception(env, what) && ok == JNI_TRUE;
    jni_end(&call);
    return good;
}

bool android_storage_read_to_cache(const char *uri, const char *name, const char *dest)
{
    JniCall call;
    if (!jni_begin(&call)) {
        return false;
    }
    jni_end(&call);
    return call_three_strings(uri, name, dest, g_read, "readToCache");
}

bool android_storage_write_from_cache(const char *uri, const char *name, const char *src)
{
    JniCall call;
    if (!jni_begin(&call)) {
        return false;
    }
    jni_end(&call);
    return call_three_strings(uri, name, src, g_write, "writeFromCache");
}

/* Permission results are queued with a request token so a late callback
 * from an earlier request cannot start a recording in a new session (B3). */
static unsigned g_mic_request;
static unsigned g_mic_ready;
static bool g_mic_value;

static void SDLCALL mic_callback(void *userdata, const char *permission, bool granted)
{
    (void)userdata;
    (void)permission;
    g_mic_value = granted;
    /* Only record the result; matching it to the live request happens in
     * android_microphone_result_ready() (B3). */
    unsigned id = g_mic_request;
    android_storage_queue_microphone(granted);
    g_mic_ready = id;
}

bool android_permission_granted(void)
{
    /* Synchronous OS check via Java checkSelfPermission. SDL's
     * RequestAndroidPermission does not call back when already granted, so a
     * cached flag or re-request is unreliable; ask the OS directly each time
     * (it is a cheap binder call, not a dialog). */
    JniCall call;
    if (!jni_begin(&call)) {
        return false;
    }
    jboolean ok = (*call.env)->CallBooleanMethod(call.env, call.activity, g_is_mic_granted);
    bool granted = !check_exception(call.env, "isMicGranted") && ok == JNI_TRUE;
    jni_end(&call);
    return granted;
}

bool android_request_microphone(void)
{
    g_mic_ready = 0;
    g_mic_request++;
    /* If the OS already grants it, complete synchronously: SDL's request does
     * not call back when already granted, which would leave the engine
     * waiting forever. */
    if (android_permission_granted()) {
        mic_callback(NULL, "android.permission.RECORD_AUDIO", true);
        return true;
    }
    return SDL_RequestAndroidPermission("android.permission.RECORD_AUDIO", mic_callback,
                                        NULL);
}

unsigned android_microphone_request_id(void)
{
    return g_mic_request;
}

bool android_microphone_result_ready(unsigned *id, bool *granted)
{
    if (g_mic_ready == 0 || g_mic_ready != g_mic_request) {
        return false; /* no result, or a stale request's result */
    }
    *id = g_mic_ready;
    *granted = g_mic_value;
    g_mic_ready = 0;
    return true;
}

#endif /* __ANDROID__ */
