/* POSIX APIs (link/unlink/getpid/open/clock_gettime) are not ISO C; request
 * them before any header so the declarations are visible under -std=c11. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "publish.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "storage_pure.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>
#endif

#define PUBLISH_PATH_CAP 1024

#if defined(_WIN32)
#define AS_PROCESS_ID() ((unsigned)GetCurrentProcessId())
#define AS_TICKS() ((unsigned long long)GetTickCount64())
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

bool publish_create_exclusive(const char *path)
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

int publish_rename_noclobber(const char *from, const char *to)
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
static unsigned long long AS_TICKS(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (unsigned long long)ts.tv_sec * 1000ull +
           (unsigned long long)(ts.tv_nsec / 1000000);
}

bool publish_create_exclusive(const char *path)
{
    int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0644);
    if (fd < 0) {
        return false;
    }
    close(fd);
    return true;
}

/* Preferred path is hard link then unlink: link() refuses to overwrite an
 * existing target, giving a true no-clobber publish on filesystems that
 * support it (ext4, APFS).  Android's external storage is FUSE/sdcardfs,
 * which returns EPERM for link(); there we fall back to an exclusive
 * target-name probe followed by rename().  The app-private Android directory
 * is owned by this app and names are ASREC_<timestamp>, so the residual TOCTOU
 * window is negligible; we never silently overwrite a *different* file because
 * the probe refuses when the target already exists. */
int publish_rename_noclobber(const char *from, const char *to)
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

void publish_make_temp_name(char *out, size_t cap)
{
    static int counter;
    snprintf(out, cap, ".angelsound-%u-%llu-%d.part", AS_PROCESS_ID(),
             AS_TICKS(), ++counter);
}

bool publish_commit(const char *dir, const char *name, const char *staged,
                    char *final_name, size_t final_cap, char *err,
                    size_t errcap)
{
    /* Candidate-exists checks are only an optimization; the real guarantee is
     * the no-clobber rename primitive below.  On any publish failure the temp
     * file is kept as a recoverable copy and the take is reported as failed -
     * never downgraded to an overwriting rename (A2). */
    for (int n = 0; n < 100; n++) {
        char candidate[PUBLISH_PATH_CAP];
        if (n == 0) {
            snprintf(candidate, sizeof(candidate), "%s", name);
        } else {
            storage_suffix_name(name, n, candidate, sizeof(candidate));
        }
        char target[PUBLISH_PATH_CAP];
        if (storage_join(target, sizeof(target), dir, candidate) < 0) {
            if (err != NULL && errcap > 0) {
                snprintf(err, errcap, "recording name too long");
            }
            return false;
        }
        int rc = publish_rename_noclobber(staged, target);
        if (rc == 0) {
            if (final_name != NULL && final_cap > 0) {
                snprintf(final_name, final_cap, "%s", candidate);
            }
            return true; /* published; temp file moved away */
        }
        if (rc == 1) {
            continue; /* target already exists: try the next suffix */
        }
        if (err != NULL && errcap > 0) {
            snprintf(err, errcap,
                     "cannot publish recording (filesystem does not support a "
                     "safe publish); partial take kept at '%s'",
                     staged);
        }
        return false;
    }
    if (err != NULL && errcap > 0) {
        snprintf(err, errcap,
                 "cannot publish recording: too many name collisions; "
                 "partial take kept at '%s'",
                 staged);
    }
    return false;
}
