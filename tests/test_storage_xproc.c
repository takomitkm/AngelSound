/* A2 cross-process test: several PROCESSES publish the SAME suggested name
 * into one directory at the same moment.  This is the race that only a real
 * second instance can express - the in-process thread test
 * (test_storage_concurrent) shares one address space, so it cannot catch a
 * primitive whose no-clobber guarantee depends on separate kernel state.
 *
 * Each child stages its own file and publishes it under the same name; the
 * parent then checks the directory: one file per child, all names distinct,
 * every payload intact.
 *
 * POSIX uses fork(); Windows re-launches this same executable with
 * "--child <dir> <payload>" and waits for it. */
/* POSIX fork/waitpid are not ISO C. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <direct.h>
#include <windows.h>
#define as_mkdir(p) _mkdir(p)
#define as_rmdir(p) _rmdir(p)
#else
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#define as_mkdir(p) mkdir(p, 0755)
#define as_rmdir(p) rmdir(p)
#endif

#include "publish.h"

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

#define DIR "test_storage_xproc_dir"
#define SAME_NAME "ASREC_xproc.wav"
#define CHILDREN 6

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

static bool file_exists(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return false;
    }
    fclose(f);
    return true;
}

/* The child does one publish and exits; the parent checks the result. */
static int run_child(const char *dir, const char *payload)
{
    char staged[512];
    char final_name[128];
    char err[256] = { 0 };
    char temp[128];
    publish_make_temp_name(temp, sizeof(temp));
    snprintf(staged, sizeof(staged), "%s/%s", dir, temp);
    if (!write_file(staged, payload)) {
        return 2;
    }
    if (!publish_commit(dir, SAME_NAME, staged, final_name, sizeof(final_name),
                        err, sizeof(err))) {
        return 3;
    }
    return 0;
}

#if defined(_WIN32)
/* Re-launch this executable as a child.  Returns the process handle. */
static HANDLE spawn_child(const char *self, const char *dir, const char *payload)
{
    char cmd[2048];
    snprintf(cmd, sizeof(cmd), "\"%s\" --child \"%s\" \"%s\"", self, dir,
             payload);
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    /* CREATE_NO_WINDOW keeps the console clean; stdout is not needed. */
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE,
                        CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        return NULL;
    }
    CloseHandle(pi.hThread);
    return pi.hProcess;
}
#endif

static void cleanup(void)
{
    for (int i = 0; i < CHILDREN + 2; i++) {
        char p[640];
        if (i == 0) {
            snprintf(p, sizeof(p), "%s/%s", DIR, SAME_NAME);
        } else {
            snprintf(p, sizeof(p), "%s/ASREC_xproc-%d.wav", DIR, i);
        }
        remove(p);
    }
    as_rmdir(DIR);
}

int main(int argc, char **argv)
{
    if (argc == 4 && strcmp(argv[1], "--child") == 0) {
        return run_child(argv[2], argv[3]);
    }

    cleanup();
    if (as_mkdir(DIR) != 0) {
        fprintf(stderr, "cannot create %s\n", DIR);
        return 1;
    }

    char payloads[CHILDREN][32];
    for (int i = 0; i < CHILDREN; i++) {
        snprintf(payloads[i], sizeof(payloads[i]), "XPROC-%d", i);
    }

#if defined(_WIN32)
    /* The child needs the path of this executable. */
    char self[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, self, (DWORD)sizeof(self));
    CHECK(n > 0 && n < sizeof(self));
    HANDLE handles[CHILDREN];
    for (int i = 0; i < CHILDREN; i++) {
        handles[i] = spawn_child(self, DIR, payloads[i]);
        CHECK(handles[i] != NULL);
    }
    for (int i = 0; i < CHILDREN; i++) {
        if (handles[i] == NULL) {
            continue;
        }
        DWORD code = 1;
        WaitForSingleObject(handles[i], 60000);
        GetExitCodeProcess(handles[i], &code);
        CloseHandle(handles[i]);
        CHECK(code == 0); /* every child published successfully */
    }
#else
    pid_t pids[CHILDREN];
    for (int i = 0; i < CHILDREN; i++) {
        pid_t pid = fork();
        CHECK(pid >= 0);
        if (pid == 0) {
            /* Child: publish one take and exit. */
            _exit(run_child(DIR, payloads[i]));
        }
        pids[i] = pid;
    }
    for (int i = 0; i < CHILDREN; i++) {
        int status = 0;
        CHECK(waitpid(pids[i], &status, 0) == pids[i]);
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    }
#endif

    /* Every child landed: one file per child, all with distinct names. */
    int found = 0;
    for (int i = 0; i < CHILDREN; i++) {
        char name[128];
        if (i == 0) {
            snprintf(name, sizeof(name), "%s", SAME_NAME);
        } else {
            snprintf(name, sizeof(name), "ASREC_xproc-%d.wav", i);
        }
        char path[640];
        snprintf(path, sizeof(path), "%s/%s", DIR, name);
        if (file_exists(path)) {
            found++;
        }
    }
    CHECK(found == CHILDREN);

    /* Each published file holds exactly its own child's payload: nothing was
     * lost and nothing was overwritten by a later child. */
    for (int i = 0; i < CHILDREN; i++) {
        bool matched = false;
        for (int n = 0; n < CHILDREN && !matched; n++) {
            char name[128];
            if (n == 0) {
                snprintf(name, sizeof(name), "%s", SAME_NAME);
            } else {
                snprintf(name, sizeof(name), "ASREC_xproc-%d.wav", n);
            }
            char path[640];
            snprintf(path, sizeof(path), "%s/%s", DIR, name);
            if (file_has(path, payloads[i])) {
                matched = true;
            }
        }
        CHECK(matched);
    }

    cleanup();
    if (failures == 0) {
        printf("test_storage_xproc: PASS (%d processes)\n", CHILDREN);
        return 0;
    }
    fprintf(stderr, "test_storage_xproc: %d failure(s)\n", failures);
    return 1;
}
