/* A2 concurrency test: several threads publish the SAME suggested name into
 * one directory at the same moment.  The no-clobber primitive must give every
 * publisher its own file: N distinct names, N intact payloads, nothing lost
 * and nothing overwritten.
 *
 * This is the real race the single-threaded test cannot express.  It does not
 * need a human to "time" it: the threads are released from a shared gate so
 * they all reach publish_rename_noclobber() together, and the assertion is on
 * the final directory state (count, uniqueness, per-file payload).
 *
 * Uses native threads (MinGW has no <threads.h>): CreateThread on Windows,
 * pthreads elsewhere. */
/* POSIX pthreads are not ISO C. */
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
typedef HANDLE as_thread;
#else
#include <pthread.h>
#include <sched.h>
#include <sys/stat.h>
#include <unistd.h>
#define as_mkdir(p) mkdir(p, 0755)
#define as_rmdir(p) rmdir(p)
typedef pthread_t as_thread;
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

#define DIR "test_storage_concurrent_dir"
#define SAME_NAME "ASREC_race.wav"
#define PUBLISHERS 8

/* Every publisher writes a payload unique to its index, so the final files can
 * be checked one-to-one against the publishers. */
static void payload_for(int index, char *out, size_t cap)
{
    snprintf(out, cap, "PAYLOAD-%d", index);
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

/* A shared start gate so every publisher races at the same moment instead of
 * running one after another.  Windows uses interlocked LONGs; POSIX uses
 * atomics.  Only one pair exists per platform, so neither is left unused. */
#if defined(_WIN32)
static volatile LONG g_ready_win;
static volatile LONG g_go_win;
#else
static int g_ready;
static bool g_go;
#endif

typedef struct {
    int index;
    char staged[512];
    char final_name[128];
    bool ok;
} Job;

static void job_run(Job *job)
{
    char payload[32];
    payload_for(job->index, payload, sizeof(payload));
    if (!write_file(job->staged, payload)) {
        job->ok = false;
        return;
    }
    /* Wait for the gate, then publish.  The staged file already exists, so
     * the only thing left to race is the rename itself. */
#if defined(_WIN32)
    InterlockedIncrement(&g_ready_win);
    while (InterlockedCompareExchange(&g_go_win, 0, 0) == 0) {
        Sleep(0);
    }
#else
    __atomic_add_fetch(&g_ready, 1, __ATOMIC_SEQ_CST);
    while (!__atomic_load_n(&g_go, __ATOMIC_SEQ_CST)) {
        sched_yield();
    }
#endif
    char err[256] = { 0 };
    job->ok = publish_commit(DIR, SAME_NAME, job->staged, job->final_name,
                             sizeof(job->final_name), err, sizeof(err));
}

#if defined(_WIN32)
static DWORD WINAPI thread_main(LPVOID arg)
{
    job_run((Job *)arg);
    return 0;
}
#else
static void *thread_main(void *arg)
{
    job_run((Job *)arg);
    return NULL;
}
#endif

static void cleanup(void)
{
    /* The first publisher lands on SAME_NAME; the rest get suffixes.  Remove
     * every candidate the run can produce. */
    char p[640];
    for (int i = 0; i < PUBLISHERS + 2; i++) {
        if (i == 0) {
            snprintf(p, sizeof(p), "%s/%s", DIR, SAME_NAME);
        } else {
            snprintf(p, sizeof(p), "%s/ASREC_race-%d.wav", DIR, i);
        }
        remove(p);
    }
    as_rmdir(DIR);
}

int main(void)
{
    cleanup();
    if (as_mkdir(DIR) != 0) {
        fprintf(stderr, "cannot create %s\n", DIR);
        return 1;
    }

    Job jobs[PUBLISHERS];
    as_thread threads[PUBLISHERS];
    memset(jobs, 0, sizeof(jobs));

    for (int i = 0; i < PUBLISHERS; i++) {
        jobs[i].index = i;
        char temp[128];
        publish_make_temp_name(temp, sizeof(temp));
        /* A per-publisher staged name: the race under test is the publish,
         * not the staging. */
        snprintf(jobs[i].staged, sizeof(jobs[i].staged), "%s/%d-%s", DIR, i, temp);
#if defined(_WIN32)
        threads[i] = CreateThread(NULL, 0, thread_main, &jobs[i], 0, NULL);
        CHECK(threads[i] != NULL);
#else
        CHECK(pthread_create(&threads[i], NULL, thread_main, &jobs[i]) == 0);
#endif
    }

    /* Wait until every publisher has staged its file and is parked at the
     * gate, then release them together. */
    for (;;) {
#if defined(_WIN32)
        LONG ready = InterlockedCompareExchange(&g_ready_win, 0, 0);
#else
        int ready = __atomic_load_n(&g_ready, __ATOMIC_SEQ_CST);
#endif
        if (ready >= PUBLISHERS) {
            break;
        }
#if defined(_WIN32)
        Sleep(1);
#else
        sched_yield();
#endif
    }
#if defined(_WIN32)
    InterlockedExchange(&g_go_win, 1);
#else
    __atomic_store_n(&g_go, true, __ATOMIC_SEQ_CST);
#endif

    for (int i = 0; i < PUBLISHERS; i++) {
#if defined(_WIN32)
        WaitForSingleObject(threads[i], INFINITE);
        CloseHandle(threads[i]);
#else
        pthread_join(threads[i], NULL);
#endif
    }

    /* Every publisher must have succeeded: the no-clobber primitive resolves
     * a collision by taking a suffix, never by failing or overwriting. */
    for (int i = 0; i < PUBLISHERS; i++) {
        CHECK(jobs[i].ok);
    }

    /* All final names are distinct: no two publishers landed on one file. */
    for (int i = 0; i < PUBLISHERS; i++) {
        for (int j = i + 1; j < PUBLISHERS; j++) {
            CHECK(strcmp(jobs[i].final_name, jobs[j].final_name) != 0);
        }
    }

    /* Each published file holds exactly its own publisher's payload: nothing
     * was lost and nothing was overwritten by a later publisher. */
    for (int i = 0; i < PUBLISHERS; i++) {
        char path[640];
        snprintf(path, sizeof(path), "%s/%s", DIR, jobs[i].final_name);
        char payload[32];
        payload_for(i, payload, sizeof(payload));
        CHECK(file_has(path, payload));
    }

    cleanup();
    if (failures == 0) {
        printf("test_storage_concurrent: PASS (%d publishers)\n", PUBLISHERS);
        return 0;
    }
    fprintf(stderr, "test_storage_concurrent: %d failure(s)\n", failures);
    return 1;
}
