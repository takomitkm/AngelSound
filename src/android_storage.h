#ifndef ANGELSOUND_ANDROID_STORAGE_H
#define ANGELSOUND_ANDROID_STORAGE_H

#if defined(__ANDROID__)

#include <stdbool.h>

/* SAF file operations.  These are called by the engine exactly when a file
 * operation happens, never as a per-frame poll of Activity state.
 *
 * `list` returns a flat [display, id, display, id, ...] array with
 * `*pair_count` take pairs, so a take can be shown by name and addressed by
 * its stable document id (A4: two takes may share a display name).
 * `key` arguments accept either a document id or a display name. */
bool android_storage_list(const char *uri, char ***pairs, int *pair_count);
bool android_storage_exists(const char *uri, const char *key);
bool android_storage_read_to_cache(const char *uri, const char *key,
                                   const char *dest);
bool android_storage_write_from_cache(const char *uri, const char *name,
                                      const char *src);
bool android_storage_delete(const char *uri, const char *key);

/* Java -> native pushes.  The Activity posts the chosen SAF URI or microphone
 * result to these; the engine consumes them on its own thread. */
bool android_storage_take_pending_folder(char **out);
void android_storage_show_picker(void);
void android_storage_queue_folder(const char *uri);

/* Runtime RECORD_AUDIO permission. Results carry the request id so stale
 * callbacks cannot start a take (B3). */
bool android_permission_granted(void);
bool android_request_microphone(void);
unsigned android_microphone_request_id(void);
bool android_microphone_result_ready(unsigned *id, bool *granted);

#endif /* __ANDROID__ */

#endif /* ANGELSOUND_ANDROID_STORAGE_H */
