/* A2 integration test: the publish path must never overwrite an existing
 * file.  Drives the real platform primitive through publish.h — MoveFileExW
 * without REPLACE_EXISTING on Windows, link+unlink or exclusive-probe+rename
 * elsewhere — with no SDL device involved, so it runs on the headless CI
 * runners (including Windows) instead of being skipped. */
/* POSIX mkdir/rmdir are not ISO C. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <direct.h>
#define as_mkdir(p) _mkdir(p)
#define as_rmdir(p) _rmdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define as_mkdir(p) mkdir(p, 0755)
#define as_rmdir(p) rmdir(p)
#endif

#include "publish.h"
#include "storage_pure.h"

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

static void remove_dir(void)
{
    /* Best-effort cleanup of every file the test may create. */
    static const char *names[] = {
        "ASREC_pubtest.wav", "ASREC_other.wav", "ASREC_other-1.wav",
        "ASREC_other-2.wav", "ASREC_missing.wav",
    };
    char p[640];
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        dir_path(p, sizeof(p), names[i]);
        remove(p);
    }
    as_rmdir(DIR);
}

int main(void)
{
    remove_dir();
    if (as_mkdir(DIR) != 0) {
        fprintf(stderr, "cannot create %s\n", DIR);
        return 1;
    }

    char err[256] = { 0 };
    char staged[512];
    char final_name[128];

    /* --- exclusive create refuses an existing file and leaves it intact. */
    char p1[640];
    dir_path(p1, sizeof(p1), NAME);
    CHECK(write_file(p1, "FIRST"));
    CHECK(!publish_create_exclusive(p1)); /* target exists: must not truncate */
    CHECK(file_has(p1, "FIRST"));

    /* --- first publish: staged -> NAME (no collision). */
    char temp[128];
    publish_make_temp_name(temp, sizeof(temp));
    snprintf(staged, sizeof(staged), "%s/%s", DIR, temp);
    CHECK(write_file(staged, "SECOND"));
    CHECK(publish_commit(DIR, "ASREC_other.wav", staged, final_name,
                         sizeof(final_name), err, sizeof(err)));
    CHECK(strcmp(final_name, "ASREC_other.wav") == 0);
    char po[640];
    dir_path(po, sizeof(po), "ASREC_other.wav");
    CHECK(file_has(po, "SECOND"));

    /* --- collision: publish again under the SAME name.  The existing file
     * must survive and the new one must land under a suffixed name. */
    publish_make_temp_name(temp, sizeof(temp));
    snprintf(staged, sizeof(staged), "%s/%s", DIR, temp);
    CHECK(write_file(staged, "THIRD"));
    char final2[128];
    CHECK(publish_commit(DIR, "ASREC_other.wav", staged, final2, sizeof(final2),
                         err, sizeof(err)));
    CHECK(strcmp(final2, "ASREC_other.wav") != 0); /* got a suffix */
    char p2[640];
    dir_path(p2, sizeof(p2), final2);
    CHECK(file_has(po, "SECOND")); /* original untouched */
    CHECK(file_has(p2, "THIRD"));

    /* --- a failed publish (missing staged file) must not create or damage
     * the target. */
    char final3[128];
    CHECK(!publish_commit(DIR, "ASREC_missing.wav", "no_such_staged_file",
                          final3, sizeof(final3), err, sizeof(err)));
    char p3[640];
    dir_path(p3, sizeof(p3), "ASREC_missing.wav");
    CHECK(file_size(p3) < 0); /* never created */

    /* --- a staged file kept on failure: the caller can still recover it. */
    CHECK(strlen(err) > 0);

    /* --- temp names are unique and never match the ASREC_*.wav scan. */
    char t1[128];
    char t2[128];
    publish_make_temp_name(t1, sizeof(t1));
    publish_make_temp_name(t2, sizeof(t2));
    CHECK(strcmp(t1, t2) != 0);
    CHECK(t1[0] == '.');
    CHECK(strstr(t1, "ASREC") == NULL);
    CHECK(strlen(t1) > 4 && strcmp(t1 + strlen(t1) - 5, ".part") == 0);

    remove_dir();
    if (failures == 0) {
        printf("test_storage_publish: PASS\n");
        return 0;
    }
    fprintf(stderr, "test_storage_publish: %d failure(s)\n", failures);
    return 1;
}
