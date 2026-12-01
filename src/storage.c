/* POSIX APIs (link/unlink/getpid/open) are not ISO C; request them before
 * any header so the declarations are visible under -std=c11. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "storage.h"

#include <SDL3/SDL.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "storage_pure.h"

#if defined(__ANDROID__)
#include "android_storage.h"
#endif

#if defined(_WIN32)
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#endif

#define PATH_CAP 1024

static char g_location[PATH_CAP];
static char g_pref[PATH_CAP];
static char g_cache[PATH_CAP];
static char g_display[PATH_CAP + 8];
static bool g_saf;

static unsigned g_folder_request;   /* incremented per request */
static unsigned g_folder_ready;     /* request id with a result, 0 = none */
static bool g_folder_canceled;
static char g_folder_value[PATH_CAP];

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

#if defined(_WIN32)
#define AS_PROCESS_ID() ((unsigned)GetCurrentProcessId())
static wchar_t *to_wide(const char *utf8)
{
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    if (wlen <= 0) {
        return NULL;
    }
    wchar_t *w = (wchar_t *)malloc((size_t)wlen * sizeof(wchar_t));
    if (w == NULL) {
        return NULL;
    }
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, w, wlen);
    return w;
}
/* Exclusive create (O_CREAT|O_EXCL equivalent). Returns true only when this
 * call created the file. */
static bool create_exclusive(const char *path)
{
    wchar_t *w = to_wide(path);
    if (w == NULL) {
        return false;
    }
    HANDLE h = CreateFileW(w, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    CloseHandle(h);
    return true;
}
/* Non-overwriting rename: 0 success, 1 target exists, -1 other error. */
static int rename_noclobber(const char *from, const char *to)
{
    wchar_t *wfrom = to_wide(from);
    wchar_t *wto = to_wide(to);
    if (wfrom == NULL || wto == NULL) {
        free(wfrom);
        free(wto);
        return -1;
    }
    BOOL ok = MoveFileExW(wfrom, wto, 0); /* no MOVEFILE_REPLACE_EXISTING */
    DWORD err = GetLastError();
    free(wfrom);
    free(wto);
    if (ok != FALSE) {
        return 0;
    }
    if (err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS) {
        return 1;
    }
    return -1;
}
#else
#define AS_PROCESS_ID() ((unsigned)getpid())
static bool create_exclusive(const char *path)
{
    int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0644);
    if (fd < 0) {
        return false;
    }
    close(fd);
    return true;
}
/* POSIX publish.  Preferred path is hard link then unlink: link() refuses to
 * overwrite an existing target, giving a true no-clobber publish on filesystems
 * that support it (ext4, APFS).  Android's external storage is FUSE/sdcardfs,
 * which returns EPERM for link(); there we fall back to an exclusive
 * target-name probe followed by rename().  The app-private Android directory
 * is owned by this app and names are ASREC_<timestamp>, so the residual TOCTOU
 * window is negligible; we never silently overwrite a *different* file because
 * the probe refuses when the target already exists. */
static int rename_noclobber(const char *from, const char *to)
{
    if (link(from, to) == 0) {
        if (unlink(from) != 0) {
            remove(from); /* best-effort cleanup of the temp name */
        }
        return 0;
    }
    if (errno == EEXIST) {
        return 1; /* target exists: caller tries the next suffix */
    }
    /* link() unsupported here (e.g. Android FUSE).  Probe the target
     * exclusively; if it already exists, report a collision so the caller
     * picks a suffix rather than overwriting. */
    int probe = open(to, O_CREAT | O_EXCL | O_WRONLY, 0644);
    if (probe < 0) {
        return (errno == EEXIST) ? 1 : -1;
    }
    close(probe);
    if (rename(from, to) != 0) {
        remove(to); /* remove the placeholder we created */
        return -1;
    }
    return 0;
}
#endif

/* App-specific temp name that never matches the ASREC_*.wav scan: it is
 * dot-prefixed and carries a .part suffix, so a live take never enters the
 * recording list (A2). */
static void make_temp_name(char *out, size_t cap)
{
    static int counter;
    snprintf(out, cap, ".angelsound-%u-%llu-%d.part", AS_PROCESS_ID(),
             (unsigned long long)SDL_GetTicks(), ++counter);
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
    make_temp_name(name, sizeof(name));
    char probe[PATH_CAP];
    if (storage_join(probe, sizeof(probe), path, name) < 0) {
        return false;
    }
    if (!create_exclusive(probe)) {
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
    g_folder_request = 0;
    g_folder_ready = 0;
    g_folder_canceled = false;
    g_folder_value[0] = '\0';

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
        char **names = NULL;
        int count = 0;
        if (!android_storage_list(g_location, &names, &count)) {
            set_err(err, errcap, "cannot list SAF folder");
            return false;
        }
        for (int i = 0; i < count; i++) {
            recordlist_add(out, names[i], names[i]); /* TODO A4: doc URI as key */
            free(names[i]);
        }
        free(names);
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
    make_temp_name(temp, sizeof(temp));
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
    /* Non-overwriting publish: try the suggested name, then numbered
     * suffixes.  Candidate-exists checks are only an optimization; the
     * real guarantee is the no-clobber rename primitive below.  On any
     * publish failure the temp file is kept as a recoverable copy and the
     * take is reported as failed - never downgraded to an overwriting
     * rename (A2). */
    for (int n = 0; n < 100; n++) {
        char candidate[PATH_CAP];
        if (n == 0) {
            snprintf(candidate, sizeof(candidate), "%s", name);
        } else {
            storage_suffix_name(name, n, candidate, sizeof(candidate));
        }
        char target[PATH_CAP];
        if (storage_join(target, sizeof(target), g_location, candidate) < 0) {
            set_err(err, errcap, "recording name too long");
            return false;
        }
        int rc = rename_noclobber(path, target);
        if (rc == 0) {
            snprintf(final_name, final_cap, "%s", candidate);
            return true; /* published; temp file moved away */
        }
        if (rc == 1) {
            continue; /* target already exists: try the next suffix */
        }
        snprintf(err, errcap,
                 "cannot publish recording (filesystem does not support a safe "
                 "publish); partial take kept at '%s'", path);
        return false;
    }
    snprintf(err, errcap,
             "cannot publish recording: too many name collisions; "
             "partial take kept at '%s'", path);
    return false;
}

bool storage_playback_path(const char *name, char *path, size_t cap, char *err,
                           size_t errcap)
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
    snprintf(cache_name, sizeof(cache_name), "play-%s", name);
    if (storage_join(path, cap, g_cache, cache_name) < 0) {
        set_err(err, errcap, "cache path too long");
        return false;
    }
    if (!android_storage_read_to_cache(g_location, name, path)) {
        set_err(err, errcap, "cannot read recording from SAF folder");
        return false;
    }
    return true;
#else
    (void)name;
    set_err(err, errcap, "SAF folder is Android-only");
    return false;
#endif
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

#if !defined(__ANDROID__)
static void SDLCALL folder_cb(void *userdata, const char *const *filelist, int filter)
{
    (void)userdata;
    (void)filter;
    g_folder_value[0] = '\0';
    g_folder_canceled = false;
    if (filelist != NULL && filelist[0] != NULL) {
        snprintf(g_folder_value, sizeof(g_folder_value), "%s", filelist[0]);
    } else {
        /* Empty list = cancel/failure; never changes the current folder. */
        g_folder_canceled = true;
    }
    g_folder_ready = g_folder_request; /* publish the result atomically */
}

bool storage_choose_folder(void)
{
    if (g_folder_ready != 0) {
        return false; /* a previous result has not been consumed */
    }
    g_folder_value[0] = '\0';
    g_folder_canceled = false;
    g_folder_request++;
    SDL_ShowOpenFolderDialog(folder_cb, NULL, NULL, g_location, false);
    return true;
}

void storage_choose_folder_path(const char *path)
{
    g_folder_value[0] = '\0';
    snprintf(g_folder_value, sizeof(g_folder_value), "%s",
             path != NULL ? path : "");
    g_folder_canceled = (path == NULL || *path == '\0');
    g_folder_request++;
    g_folder_ready = g_folder_request; /* synchronous result */
}

int storage_poll_folder(void)
{
    if (g_folder_ready == 0) {
        return 0; /* no result yet: keep waiting, do not clear anything */
    }
    g_folder_ready = 0;
    if (g_folder_canceled) {
        g_folder_value[0] = '\0';
        return -1;
    }
    return 1;
}

bool storage_apply_pending_folder(void)
{
    return apply_location(g_folder_value, false, NULL, 0);
}
#endif /* !__ANDROID__ */
