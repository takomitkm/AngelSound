#ifndef ANGELSOUND_PLATFORM_PORT_H
#define ANGELSOUND_PLATFORM_PORT_H

/* Narrow platform hooks used by the portable engine.  Android implements
 * these with Activity/SAF/permission APIs; desktop implements the folder
 * picker with SDL's native dialog and treats microphone permission as always
 * granted.  The engine talks only to this struct, not to JNI or Activity. */

#include <stdbool.h>

typedef struct EnginePlatform {
    void (*request_folder_picker)(void);
    bool (*permission_granted)(void);
    bool (*request_microphone)(unsigned *token);
    bool (*microphone_result_ready)(unsigned *token, bool *granted);
    /* Optional initial window size.  Leave zero to use engine defaults. */
    void (*window_size)(int *width, int *height);
    /* Optional SDL window flags.  Zero means the desktop default. */
    unsigned (*window_flags)(void);
    /* Whether Browse can open the recordings directory directly. */
    bool (*supports_browse)(void);
} EnginePlatform;

void engine_set_platform(const EnginePlatform *platform);

#endif /* ANGELSOUND_PLATFORM_PORT_H */
