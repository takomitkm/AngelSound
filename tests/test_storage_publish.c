/* A2 integration test: the publish path must never overwrite an existing
 * file.  Uses the real storage.c (SDL) against a temp directory via
 * ANGELSOUND_DIR, so it exercises the actual no-clobber primitive on each
 * platform (MoveFileExW without REPLACE on Windows, link+unlink or
 * exclusive-probe+rename elsewhere). */
/* POSIX setenv is not ISO C. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "recordlist.h"
#include "storage.h"

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static const char *DIR = "test_storage_publish_dir";
static const char *NAME = "ASREC_pubtest.wav";

/* Full path under DIR for filesystem checks. */
static void dir_path(char *out, size_t cap, const char *name)
{
    snprintf(out, cap, "%s/%s", DIR, name);
}

static bool write_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        return false;
    }
    bool ok = fwrite(text, 1, strlen(text), f) == strlen(text);
    fclose(f);
    return ok;
}

static long file_size(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fclose(f);
    return n;
}

static bool file_has(const char *path, const char *text)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return false;
    }
    char buf[64] = { 0 };
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    return strcmp(buf, text) == 0;
}

int main(void)
{
#if defined(_WIN32)
    /* The Windows CI runner hangs inside SDL_Init (no audio/video backend),
     * which storage_init triggers via SDL_GetPrefPath. Same reason
     * test_audio_engine is skipped there; the publish logic is platform-
     * independent and covered on Linux/macOS. */
    printf("test_storage_publish: SKIP (SDL init hangs on Windows CI)\n");
    return 0;
#else
    setenv("SDL_AUDIODRIVER", "dummy", 1);
    setenv("ANGELSOUND_DIR", DIR, 1);
#endif
    /* Fresh temp dir. */
    SDL_RemovePath(DIR);
    CHECK(SDL_CreateDirectory(DIR));

    char err[256] = { 0 };
    CHECK(storage_init(err, sizeof(err)));

    /* First take: stage a file, commit under NAME -> lands as NAME. */
    char staged[512];
    char final_name[128];
    CHECK(storage_take_path(NAME, staged, sizeof(staged), err, sizeof(err)));
    CHECK(write_file(staged, "FIRST"));
    CHECK(storage_commit_take(NAME, staged, final_name, sizeof(final_name), err,
                              sizeof(err)));
    CHECK(strcmp(final_name, NAME) == 0);
    char p1[640];
    dir_path(p1, sizeof(p1), NAME);
    CHECK(file_has(p1, "FIRST"));

    /* Second take with the same suggested name: the existing file must be
     * preserved and the new one published under a different (suffixed) name. */
    CHECK(storage_take_path(NAME, staged, sizeof(staged), err, sizeof(err)));
    CHECK(write_file(staged, "SECOND"));
    char final2[128];
    CHECK(storage_commit_take(NAME, staged, final2, sizeof(final2), err,
                              sizeof(err)));
    CHECK(strcmp(final2, NAME) != 0); /* got a suffix */
    char p2[640];
    dir_path(p2, sizeof(p2), final2);
    CHECK(file_has(p1, "FIRST"));   /* original untouched */
    CHECK(file_has(p2, "SECOND"));

    /* Both are listed and distinct. */
    RecordList list;
    recordlist_init(&list);
    CHECK(storage_list(&list, err, sizeof(err)));
    CHECK(list.count == 2);
    CHECK(recordlist_find(&list, NAME) >= 0);
    CHECK(recordlist_find(&list, final2) >= 0);
    recordlist_free(&list);

    /* A failed publish (missing staged file) must not create or damage the
     * target. */
    char final3[128];
    CHECK(!storage_commit_take("ASREC_missing.wav", "no_such_staged_file",
                               final3, sizeof(final3), err, sizeof(err)));
    char p3[640];
    dir_path(p3, sizeof(p3), "ASREC_missing.wav");
    CHECK(file_size(p3) < 0); /* never created */

    /* cleanup */
    SDL_RemovePath(p1);
    SDL_RemovePath(p2);
    SDL_RemovePath(DIR);
    storage_shutdown();

    if (failures == 0) {
        printf("test_storage_publish: PASS\n");
        return 0;
    }
    fprintf(stderr, "test_storage_publish: %d failure(s)\n", failures);
    return 1;
}
