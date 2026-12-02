#ifndef ANGELSOUND_PUBLISH_H
#define ANGELSOUND_PUBLISH_H

/* Filesystem primitives behind the non-overwriting publish path (A2).
 * SDL-free on purpose: the platform branches (MoveFileExW without
 * REPLACE_EXISTING on Windows, link+unlink or exclusive-probe+rename
 * elsewhere) are the part that must be tested on every platform, and the
 * SDL device boundary makes that impossible on a headless runner. */

#include <stdbool.h>
#include <stddef.h>

/* Create the file only if it does not exist (O_CREAT|O_EXCL equivalent).
 * Returns true only when this call created it. */
bool publish_create_exclusive(const char *path);

/* Move `from` to `to` without ever overwriting an existing `to`.
 * 0 = published (from is gone), 1 = target exists (nothing changed),
 * -1 = other error (nothing published). */
int publish_rename_noclobber(const char *from, const char *to);

/* App-specific staging name: dot-prefixed with a .part suffix so a live take
 * never matches the ASREC_*.wav scan, and process/call unique so two
 * instances cannot collide. */
void publish_make_temp_name(char *out, size_t cap);

/* Publish `staged` into `dir` under `name`, resolving collisions with
 * numeric suffixes.  `final_name` receives the name actually used.  On
 * failure the staged file is left where it is (recoverable) and nothing is
 * overwritten. */
bool publish_commit(const char *dir, const char *name, const char *staged,
                    char *final_name, size_t final_cap, char *err,
                    size_t errcap);

#endif /* ANGELSOUND_PUBLISH_H */
