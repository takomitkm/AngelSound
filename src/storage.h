#ifndef ANGELSOUND_STORAGE_H
#define ANGELSOUND_STORAGE_H

/* Recordings location: a filesystem directory on desktop, an app-specific
 * directory on Android, or (after picking one) an Android SAF tree URI.
 * Pure string helpers live in storage_pure.h and are unit-tested. */

#include <stdbool.h>
#include <stddef.h>

#include "recordlist.h"

bool storage_init(char *err, size_t errcap);
void storage_shutdown(void);

const char *storage_display(void);
bool storage_list(RecordList *out, char *err, size_t errcap);
bool storage_make_name(char *name, size_t cap);
/* staging path for the new take (app-specific temp name, never matches the
 * recording scan).  The final name is only published in storage_commit_take. */
bool storage_take_path(const char *name, char *path, size_t cap, char *err,
                       size_t errcap);
/* Publish the staged file under a non-overwriting primitive.  `name` is the
 * suggested final name; `final_name` receives the real one (may carry a
 * numeric suffix when a collision was resolved).  On failure the staged file
 * is kept as a recoverable copy. */
bool storage_commit_take(const char *name, const char *path, char *final_name,
                         size_t final_cap, char *err, size_t errcap);
/* Resolve a take for playback.  `key` addresses it (a document id on SAF, or
 * the file name for a plain directory); `name` is the display name, used to
 * build the SAF cache file name and as the path for a plain directory. */
bool storage_playback_path(const char *key, const char *name, char *path,
                           size_t cap, char *err, size_t errcap);
/* Drop the private cache copy a SAF playback may have made.  A no-op for a
 * plain directory (playback reads the real file in place) and safe to call
 * for a name that was never cached. */
void storage_release_playback(const char *name);
bool storage_delete(const char *name, char *err, size_t errcap);

/* One-shot folder application.  `location` is either a filesystem path or an
 * Android SAF `content://` tree URI; `saf` selects the access backend. */
bool storage_set_location(const char *location, bool saf, char *err, size_t errcap);

#endif /* ANGELSOUND_STORAGE_H */