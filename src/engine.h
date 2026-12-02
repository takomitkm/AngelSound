#ifndef ANGELSOUND_ENGINE_H
#define ANGELSOUND_ENGINE_H

/* Native engine lifecycle.  On Android these are called from the Activity
 * through a thin JNI port; on desktop `main()` uses the same functions as a
 * thin wrapper.  The engine itself has no JNI or Activity dependencies. */

#include <stdbool.h>

#include "platform_port.h"

void engine_set_smoke(bool enabled);
void engine_set_platform(const EnginePlatform *platform);
int  engine_create(int width, int height);
void engine_start(void);
void engine_pause(void);
void engine_resume(void);
void engine_stop(void);
void engine_request_stop(void);
/* Push a folder URI or path chosen by the platform port. */
void engine_set_folder(const char *uri_or_path);
/* Ask the platform port to show the native folder picker. */
void engine_request_folder_picker(void);

#endif /* ANGELSOUND_ENGINE_H */
