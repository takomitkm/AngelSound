#include "storage.h"

#include <SDL3/SDL.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "storage_pure.h"
#include "publish.h"

#if defined(__ANDROID__)
#include "android_storage.h"
#endif

#define PATH_CAP 1024

static char g_location[PATH_CAP];
static char g_pref[PATH_CAP];
static char g_cache[PATH_CAP];
static char g_display[PATH_CAP + 8];
static bool g_saf;

static void set_err(char *err, size_t cap, const char *text)
{
    if (err != NULL && cap > 0) {
        snprintf(err, cap, "%s", text);
    }
}

static void update_display(void)
{
    if (g_saf) {
        snprintf(g_display, sizeof(g_display), "SAF: %s", g_location);
    } else {
        snprintf(g_display, sizeof(g_display), "%s", g_location);
    }
}

static bool path_is_dir(const char *path)
{
    SDL_PathInfo info;
    return SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_DIRECTORY;
}

/* Check that a plain directory really accepts writes.  Android's scoped
 * storage makes Java's canWrite() report false for public folders that the
 * native layer can still write, so probe with a real file instead.
 *
 * The probe creates a file with a process-unique exclusive name, so it
 * never touches an existing .angelsound-write-test file and only removes
 * what this call created (A2). */
static bool path_is_writable(const char *path)
{
    char name[PATH_CAP];
    publish_make_temp_name(name, sizeof(name));
    char probe[PATH_CAP];
    if (storage_join(probe, sizeof(probe), path, name) < 0) {
        return false;
    }
    if (!publish_create_exclusive(probe)) {
        return false;
    }
    /* The file was just created by us; remove it, ignoring any race. */
    remove(probe);
    return true;
}

static void default_location(char *out, size_t cap)
{
#if defined(__ANDROID__)
    const char *base = SDL_GetAndroidExternalStoragePath();
    if (base == NULL || *base == '\0') {
        base = SDL_GetAndroidInternalStoragePath();
    }
    if (base != NULL && *base != '\0') {
        storage_join(out, cap, base, "AngelSound");
        return;
    }
    snprintf(out, cap, "AngelSound");
#else
    const char *env = getenv("ANGELSOUND_DIR");
    if (env != NULL && *env != '\0') {
        snprintf(out, cap, "%s", env);
        return;
    }
    const char *music = SDL_GetUserFolder(SDL_FOLDER_MUSIC);
    if (music != NULL && *music != '\0') {
        storage_join(out, cap, music, "AngelSound");
        return;
    }
    snprintf(out, cap, "AngelSound");
#endif
}

static void settings_path(char *out, size_t cap)
{
    out[0] = '\0';
    if (g_pref[0] != '\0') {
        storage_join(out, cap, g_pref, "settings.txt");
    }
}

/* Persist the candidate location.  Returns false on any failure so the
 * caller can keep the previous in-memory setting (B1). */
static bool save_settings(const char *location)
{
    char path[PATH_CAP];
    char text[PATH_CAP + 32];
    settings_path(path, sizeof(path));
    if (path[0] == '\0') {
        return false;
    }
    int len = storage_format_settings(location, text, sizeof(text));
    if (len <= 0) {
        return false;
    }
    return SDL_SaveFile(path, text, (size_t)len);
}

static bool apply_location(const char *location, bool saf, char *err, size_t errcap);

bool storage_set_location(const char *location, bool saf, char *err, size_t errcap)
{
    return apply_location(location, saf, err, errcap);
}

static bool apply_location(const char *location, bool saf, char *err, size_t errcap)
{
    if (location == NULL || *location == '\0') {
        set_err(err, errcap, "empty recordings folder");
        return false;
    }
    if (!saf && !path_is_dir(location) && !SDL_CreateDirectory(location)) {
        set_err(err, errcap, "cannot create recordings folder");
        return false;
    }
    if (!saf && !path_is_writable(location)) {
        set_err(err, errcap, "recordings folder is not writable");
        return false;
    }
    /* Persist before switching: a save failure leaves the previous
     * location and list intact (B1). */
    if (!save_settings(location)) {
        set_err(err, errcap, "cannot save recordings folder setting");
        return false;
    }
    snprintf(g_location, sizeof(g_location), "%s", location);
    g_saf = saf;
    update_display();
    return true;
}

bool storage_init(char *err, size_t errcap)
{
    g_location[0] = '\0';
    g_pref[0] = '\0';
    g_cache[0] = '\0';
    g_saf = false;

    char *pref = SDL_GetPrefPath("Aimo", "AngelSound");
    if (pref != NULL) {
        snprintf(g_pref, sizeof(g_pref), "%s", pref);
        SDL_free(pref);
        storage_join(g_cache, sizeof(g_cache), g_pref, "cache");
        SDL_CreateDirectory(g_cache);
    }

#if !defined(__ANDROID__)
    /* ANGELSOUND_DIR overrides the saved setting for this run only; it is
     * never written back to settings.txt (README contract, B1). */
    const char *env = getenv("ANGELSOUND_DIR");
    if (env != NULL && *env != '\0') {
        snprintf(g_location, sizeof(g_location), "%s", env);
    }
#endif
    if (g_location[0] == '\0') {
        char settings[PATH_CAP];
        settings_path(settings, sizeof(settings));
        if (settings[0] != '\0') {
            size_t size = 0;
            char *data = SDL_LoadFile(settings, &size);
            if (data != NULL) {
                char value[PATH_CAP];
                if (storage_parse_settings(data, value, sizeof(value)) > 0) {
                    snprintf(g_location, sizeof(g_location), "%s", value);
                }
                SDL_free(data);
            }
        }
    }

    if (g_location[0] == '\0') {
        default_location(g_location, sizeof(g_location));
    }
    g_saf = storage_is_saf(g_location);
    if (!g_saf && !path_is_dir(g_location)) {
        if (!SDL_CreateDirectory(g_location)) {
            default_location(g_location, sizeof(g_location));
            g_saf = storage_is_saf(g_location);
            if (!g_saf && !SDL_CreateDirectory(g_location)) {
                snprintf(g_location, sizeof(g_location), ".");
            }
        }
    }
    update_display();
    (void)err;
    (void)errcap;
    return true;
}

void storage_shutdown(void)
{
}

const char *storage_display(void)
{
    return g_display;
}

static bool name_exists(const char *name)
{
    if (g_saf) {
#if defined(__ANDROID__)
        return android_storage_exists(g_location, name);
#else
        return false;
#endif
    }
    char path[PATH_CAP];
    if (storage_join(path, sizeof(path), g_location, name) < 0) {
        return true;
    }
    SDL_PathInfo info;
    return SDL_GetPathInfo(path, &info);
}

bool storage_list(RecordList *out, char *err, size_t errcap)
{
    recordlist_clear(out);
    if (g_saf) {
#if defined(__ANDROID__)
        char **pairs = NULL;
        int count = 0;
        if (!android_storage_list(g_location, &pairs, &count)) {
            set_err(err, errcap, "cannot list SAF folder");
            return false;
        }
        /* pairs is [display, id, display, id, ...]: show the display name,
         * address the take by its stable document id so two takes with the
         * same name stay distinct (A4). */
        for (int i = 0; i < count; i++) {
            const char *display = pairs[i * 2];
            const char *id = pairs[i * 2 + 1];
            recordlist_add(out, display, id);
            free(pairs[i * 2]);
            free(pairs[i * 2 + 1]);
        }
        free(pairs);
#else
        set_err(err, errcap, "SAF folder is Android-only");
        return false;
#endif
    } else {
        int count = 0;
        char **items = SDL_GlobDirectory(g_location, "ASREC_*.wav", 0, &count);
        if (items == NULL) {
            set_err(err, errcap, SDL_GetError());
            return false;
        }
        for (int i = 0; i < count; i++) {
            /* Only regular files enter the list: SDL_GlobDirectory matches
             * names, not types, so a directory named ASREC_*.wav must not
             * be listable (and therefore deletable) as a recording (A5). */
            char full[PATH_CAP];
            SDL_PathInfo info;
            if (storage_join(full, sizeof(full), g_location, items[i]) < 0 ||
                !SDL_GetPathInfo(full, &info) || info.type != SDL_PATHTYPE_FILE) {
                continue;
            }
            /* Stable key = the full child file name, never a truncated
             * display name (A5). */
            recordlist_add(out, items[i], items[i]);
        }
        SDL_free(items);
    }
    recordlist_sort(out);
    return true;
}

bool storage_make_name(char *name, size_t cap)
{
    char base[64];
    SDL_Time ticks = 0;
    SDL_DateTime dt;
    memset(&dt, 0, sizeof(dt));
    if (!SDL_GetCurrentTime(&ticks) || !SDL_TimeToDateTime(ticks, &dt, true)) {
        snprintf(base, sizeof(base), "ASREC_%u.wav", (unsigned)SDL_GetTicks());
    } else if (storage_format_take_name(dt.year, dt.month, dt.day, dt.hour, dt.minute,
                                        dt.second, base, sizeof(base)) < 0) {
        return false;
    }
    for (int n = 0; n < 100; n++) {
        storage_suffix_name(base, n, name, cap);
        if (!name_exists(name)) {
            return true;
        }
    }
    return false;
}

bool storage_take_path(const char *name, char *path, size_t cap, char *err,
                       size_t errcap)
{
    (void)name;
    /* The take is recorded into an app-specific temp name first: it never
     * matches the ASREC_*.wav scan, so a live or failed take never enters
     * the recording list (A2).  The WAV writer creates it exclusively (no
     * truncation of an existing file); the final name is only published
     * with a non-overwriting primitive in storage_commit_take(). */
    char temp[128];
    publish_make_temp_name(temp, sizeof(temp));
    if (g_saf) {
        if (g_cache[0] == '\0' || storage_join(path, cap, g_cache, temp) < 0) {
            set_err(err, errcap, "no cache folder for SAF recording");
            return false;
        }
        return true;
    }
    if (storage_join(path, cap, g_location, temp) < 0) {
        set_err(err, errcap, "recording path too long");
        return false;
    }
    return true;
}

bool storage_commit_take(const char *name, const char *path, char *final_name,
                         size_t final_cap, char *err, size_t errcap)
{
    if (g_saf) {
#if defined(__ANDROID__)
    if (!android_storage_write_from_cache(g_location, name, path)) {
        set_err(err, errcap, "cannot write recording into SAF folder");
        return false;
    }
    SDL_RemovePath(path);
    snprintf(final_name, final_cap, "%s", name);
    return true;
#else
    (void)name;
    (void)path;
    (void)final_name;
    (void)final_cap;
    set_err(err, errcap, "SAF folder is Android-only");
    return false;
#endif
    }
    return publish_commit(g_location, name, path, final_name, final_cap, err,
                          errcap);
}

/* SAF playback copies the take into the private cache under a name derived
 * from the take.  `key` addresses the document (document id or display name);
 * `name` is only used to build the cache file name, so it must be a display
 * name (a document id contains '/' and ':'). */
bool storage_playback_path(const char *key, const char *name, char *path,
                           size_t cap, char *err, size_t errcap)
{
    if (!g_saf) {
        if (storage_join(path, cap, g_location, name) < 0) {
            set_err(err, errcap, "recording path too long");
            return false;
        }
        return true;
    }
#if defined(__ANDROID__)
    char cache_name[128];
    if (storage_playback_cache_name(name, cache_name, sizeof(cache_name)) < 0) {
        set_err(err, errcap, "cache path too long");
        return false;
    }
    if (storage_join(path, cap, g_cache, cache_name) < 0) {
        set_err(err, errcap, "cache path too long");
        return false;
    }
    if (!android_storage_read_to_cache(g_location, key, path)) {
        set_err(err, errcap, "cannot read recording from SAF folder");
        return false;
    }
    return true;
#else
    (void)key;
    set_err(err, errcap, "SAF folder is Android-only");
    return false;
#endif
}

void storage_release_playback(const char *name)
{
    /* A SAF playback copies the take into the private cache because the
     * player needs a real file path.  Nothing else owns that copy, so it has
     * to be dropped when playback ends (or the take is deleted) - otherwise
     * every played take leaves a full-size duplicate behind (B: cache leak).
     * A plain directory plays the real file in place and has no cache copy. */
    if (!g_saf || name == NULL || name[0] == '\0' || g_cache[0] == '\0') {
        return;
    }
    char cache_name[128];
    if (storage_playback_cache_name(name, cache_name, sizeof(cache_name)) < 0) {
        return; /* too long: it was never written under this name */
    }
    char path[PATH_CAP];
    if (storage_join(path, sizeof(path), g_cache, cache_name) < 0) {
        return; /* too long: it was never written under this name */
    }
    SDL_RemovePath(path); /* best effort: missing is fine */
}

bool storage_delete(const char *name, char *err, size_t errcap)
{
    if (g_saf) {
#if defined(__ANDROID__)
        if (!android_storage_delete(g_location, name)) {
            set_err(err, errcap, "cannot delete SAF recording");
            return false;
        }
        return true;
#else
        set_err(err, errcap, "SAF folder is Android-only");
        return false;
#endif
    }
    char path[PATH_CAP];
    if (storage_join(path, sizeof(path), g_location, name) < 0) {
        set_err(err, errcap, "recording path too long");
        return false;
    }
    if (!SDL_RemovePath(path)) {
        set_err(err, errcap, SDL_GetError());
        return false;
    }
    return true;
}

