#include <SDL3/SDL.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"
#include "engine.h"
#include "practice.h"
#include "recordlist.h"
#include "storage.h"
#include "storage_pure.h"
#include "ui.h"

#if defined(__ANDROID__)
#include <SDL3/SDL_main.h>
#include <jni.h>
#include "android_storage.h"
#endif

#define REC_NAME_CAP 64
#define PATH_CAP 1024

typedef struct {
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Mutex *lock;
    AudioEngine *engine;
    Ui *ui;

    Practice practice;
    RecordList list;
    const char **names; /* display-name view of list.items, rebuilt per frame */
    int names_cap;
    UiModel model;

    char rec_name[REC_NAME_CAP];
    char rec_path[PATH_CAP];
    uint64_t rec_start_ticks;
    bool permission_pending;
    unsigned permission_token;
    char play_key[PATH_CAP]; /* identity of the currently played item */
    bool play_key_valid;

    bool background_stopped;
    char background_name[REC_NAME_CAP];
} App;

static char g_input_label[160];
static char g_folder_label[PATH_CAP + 16];

static void refresh_input_label(const App *app)
{
    char name[128];
    audio_input_name(app->engine, audio_selected_input(app->engine), name, sizeof(name));
    snprintf(g_input_label, sizeof(g_input_label), "Input: %s", name);
}

static void sync_name_view(App *app);

static void refresh_files(App *app)
{
    char err[256];
    if (!storage_list(&app->list, err, sizeof(err))) {
        ui_set_error(app->ui, err);
    }
    sync_name_view(app);
}

/* Rebuild the display-name view (`names`) from `list`.  The renderer indexes
 * `model.files[i]` for every i < file_count, so this must run after ANY change
 * to `list` - a list mutation that skips it hands the renderer a non-NULL
 * count with a NULL (or stale) array and crashes on the first row. */
static void sync_name_view(App *app)
{
    if (app->list.count > app->names_cap) {
        const char **grown =
            realloc(app->names, sizeof(char *) * (size_t)app->list.count);
        if (grown != NULL) {
            app->names = grown;
            app->names_cap = app->list.count;
        }
    }
    for (int i = 0; i < app->list.count && i < app->names_cap; i++) {
        app->names[i] = recordlist_name(&app->list, i);
    }
    app->model.file_count = app->list.count;
    app->model.files = app->names;
    ui_clamp_selection(&app->model);
}

static void open_directory(const char *path)
{
#ifdef _WIN32
    const char *args[] = { "explorer.exe", path, NULL };
#elif defined(__APPLE__)
    const char *args[] = { "open", path, NULL };
#else
    const char *args[] = { "xdg-open", path, NULL };
#endif
    SDL_Process *proc = SDL_CreateProcess(args, false);
    if (proc != NULL) {
        SDL_DestroyProcess(proc);
    }
}

static void show_about(SDL_Window *window)
{
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "About AngelSound",
                             "AngelSound - pseudo-voice practice recorder\n"
                             "C + SDL3 rewrite of MoeDisk/AngelSound (Delphi).\n\n"
                             "Recordings are saved as ASREC_*.wav in the recordings folder "
                             "(default: Music/AngelSound; use Folder to change).\n"
                             "Capture uses the microphone's native format with no "
                             "resampling or format conversion.\n\n"
                             "Keys: R record · S stop · Space play/pause · "
                             "Del delete · B browse",
                             window);
}

static bool confirm_delete(SDL_Window *window, const char *name)
{
    const SDL_MessageBoxButtonData buttons[] = {
        { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel" },
        { SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Delete" },
    };
    char msg[512];
    snprintf(msg, sizeof(msg), "Delete '%s'?\nThis cannot be undone.", name);
    SDL_MessageBoxData mb;
    memset(&mb, 0, sizeof(mb));
    mb.flags = SDL_MESSAGEBOX_WARNING;
    mb.window = window;
    mb.title = "Delete recording";
    mb.message = msg;
    mb.numbuttons = 2;
    mb.buttons = buttons;
    int id = 0;
    return SDL_ShowMessageBox(&mb, &id) && id == 1;
}

static void format_seconds(uint64_t frames, uint32_t rate, char *out, size_t cap)
{
    practice_format_time(rate > 0 ? frames * 1000 / rate : 0, out, cap);
}

static void start_recording(App *app)
{
    char e[256];
    SDL_LockMutex(app->lock);
    if (audio_state(app->engine) != AUDIO_STATE_IDLE) {
        SDL_UnlockMutex(app->lock);
        return;
    }
    if (!storage_make_name(app->rec_name, sizeof(app->rec_name))) {
        SDL_UnlockMutex(app->lock);
        ui_set_error(app->ui, "Cannot create a unique recording name");
        return;
    }
    if (!storage_take_path(app->rec_name, app->rec_path, sizeof(app->rec_path), e,
                           sizeof(e))) {
        SDL_UnlockMutex(app->lock);
        ui_set_error(app->ui, e);
        return;
    }
    if (!audio_start_recording(app->engine, app->rec_path, e, sizeof(e))) {
        SDL_UnlockMutex(app->lock);
        ui_set_error(app->ui, e);
        return;
    }
    app->rec_start_ticks = SDL_GetTicks();
    practice_take_start(&app->practice, app->rec_start_ticks);
    SDL_UnlockMutex(app->lock);
    char toast[192];
    snprintf(toast, sizeof(toast), "Recording %s ...", app->rec_name);
    ui_set_status(app->ui, toast);
}

/* Shared take-finalization contract (A3): stop the capture, close the
 * WAV, commit it and count it as a take exactly once.  User Stop, quit and
 * the background finalizer all go through this so a take is never sealed
 * twice and a failed take is never reported as saved.  Callers must not
 * hold app->lock.  Returns true only when the take was committed and
 * counted as a saved take. */
static bool finalize_take(App *app, bool report)
{
    SDL_LockMutex(app->lock);
    if (audio_state(app->engine) != AUDIO_STATE_RECORDING) {
        SDL_UnlockMutex(app->lock);
        return false;
    }
    char e[256];
    uint64_t frames = 0;
    bool ok = audio_stop_recording(app->engine, &frames, e, sizeof(e));
    if (!ok) {
        /* Capture or file failure: report it, keep the (possibly partial)
         * file recoverable, and never add it as a saved take. */
        SDL_UnlockMutex(app->lock);
        if (report) {
            ui_set_error(app->ui, e);
        }
        return false;
    }
    practice_take_stop(&app->practice, SDL_GetTicks());
    char final_name[REC_NAME_CAP];
    if (!storage_commit_take(app->rec_name, app->rec_path, final_name,
                             sizeof(final_name), e, sizeof(e))) {
        SDL_UnlockMutex(app->lock);
        if (report) {
            ui_set_error(app->ui, e);
        }
        return false;
    }
    snprintf(app->rec_name, sizeof(app->rec_name), "%s", final_name);
    bool added = recordlist_add(&app->list, final_name, final_name);
    (void)added;
    recordlist_sort(&app->list);
    app->model.selected = recordlist_find(&app->list, final_name);
    /* The list just grew: rebuild the display-name view before the next
     * frame, otherwise the renderer indexes a NULL array when the first take
     * is recorded into an empty folder (crash: ui_render, fault addr 0x0). */
    sync_name_view(app);
    if (report) {
        char dur[32], toast[192];
        format_seconds(frames, (uint32_t)audio_record_rate(app->engine), dur, sizeof(dur));
        if (audio_recording_limited(app->engine)) {
            snprintf(toast, sizeof(toast), "Saved %s (%s, truncated: 4 GB WAV limit)",
                     app->rec_name, dur);
        } else {
            snprintf(toast, sizeof(toast), "Saved %s (%s)", app->rec_name, dur);
        }
        ui_set_status(app->ui, toast);
    }
    SDL_UnlockMutex(app->lock);
    return true;
}

static void stop_recording(App *app)
{
    finalize_take(app, true);
}

static void cycle_input(App *app)
{
    audio_cycle_input(app->engine);
    refresh_input_label(app);
    ui_set_status(app->ui, g_input_label);
}

static void handle_play(App *app)
{
    if (app->model.selected < 0 || app->model.selected >= app->list.count) {
        return;
    }
    char path[PATH_CAP], e[256];
    const char *name = recordlist_name(&app->list, app->model.selected);
    if (name == NULL || !storage_playback_path(name, path, sizeof(path), e, sizeof(e))) {
        ui_set_error(app->ui, e);
        return;
    }
    SDL_LockMutex(app->lock);
    AudioState st = audio_state(app->engine);
    if (st == AUDIO_STATE_RECORDING) {
        /* A live take must not be interrupted by playback (A1). */
        SDL_UnlockMutex(app->lock);
        ui_set_error(app->ui, "Cannot play while recording");
        return;
    }
    /* Play always plays the selected item from its start.  Paused A +
     * selecting B + Play plays B from the start; continuing the previously
     * opened take is Resume/Space's job (A1). */
    if (st == AUDIO_STATE_PLAYING || st == AUDIO_STATE_PAUSED) {
        audio_stop_playback(app->engine);
    }
    bool ok = audio_play(app->engine, path, e, sizeof(e));
    if (ok) {
        snprintf(app->play_key, sizeof(app->play_key), "%s",
                 recordlist_key(&app->list, app->model.selected));
        app->play_key_valid = true;
    } else {
        app->play_key_valid = false;
    }
    SDL_UnlockMutex(app->lock);
    if (!ok) {
        ui_set_error(app->ui, e);
    }
}

static void handle_delete(App *app)
{
    if (app->model.selected < 0 || app->model.selected >= app->list.count) {
        return;
    }
    /* Stable identity, not a truncated display name (A5).  The same key is
     * used for confirmation, deletion and list removal. */
    const char *key = recordlist_key(&app->list, app->model.selected);
    const char *shown = recordlist_name(&app->list, app->model.selected);
    if (key == NULL || shown == NULL) {
        return;
    }
    char label[PATH_CAP];
    snprintf(label, sizeof(label), "%s", shown);
    if (!confirm_delete(app->window, label)) {
        return;
    }
    SDL_LockMutex(app->lock);
    if (audio_state(app->engine) == AUDIO_STATE_RECORDING) {
        /* Never tear down the file state while a take is live (A1). */
        SDL_UnlockMutex(app->lock);
        ui_set_error(app->ui, "Cannot delete while recording");
        return;
    }
    bool victim_is_active = app->play_key_valid &&
                            strcmp(key, app->play_key) == 0;
    SDL_UnlockMutex(app->lock);
    char err[256];
    if (!storage_delete(key, err, sizeof(err))) {
        ui_set_error(app->ui, err);
        return;
    }
    /* Stop playback only after a successful delete of the active item.
     * Deleting B while A plays, or a failed delete, leaves A playing (A5). */
    if (victim_is_active) {
        SDL_LockMutex(app->lock);
        audio_stop_playback(app->engine);
        SDL_UnlockMutex(app->lock);
        app->play_key_valid = false;
    }
    int idx = recordlist_find(&app->list, key);
    if (idx >= 0) {
        recordlist_remove(&app->list, idx);
    }
    refresh_files(app); /* rebuild the name/identity view */
    app->model.selected = -1;
    char toast[PATH_CAP + 16];
    snprintf(toast, sizeof(toast), "Deleted %s", label);
    ui_set_status(app->ui, toast);
}

static void handle_folder(App *app)
{
    engine_request_folder_picker();
    ui_set_status(app->ui, "Choose a recordings folder ...");
}

static void handle_action(App *app, UiAction action)
{
    switch (action) {
    case UI_ACTION_RECORD:
        if (audio_state(app->engine) != AUDIO_STATE_IDLE) {
            break;
        }
#if defined(__ANDROID__)
        /* Already granted in this session: start immediately. Otherwise make
         * one tokenized request; double-taps are blocked while pending, and a
         * stale result from an earlier request is rejected by the token check
         * in the frame loop (B3). */
        if (android_permission_granted()) {
            start_recording(app);
            break;
        }
        if (app->permission_pending) {
            break;
        }
        if (android_request_microphone()) {
            app->permission_pending = true;
            app->permission_token = android_microphone_request_id();
            ui_set_status(app->ui, "Waiting for microphone permission ...");
        } else {
            ui_set_error(app->ui, "Cannot request microphone permission");
        }
        break;
#endif
        start_recording(app);
        break;
    case UI_ACTION_STOP:
        stop_recording(app);
        break;
    case UI_ACTION_PLAY:
        handle_play(app);
        break;
    case UI_ACTION_PAUSE:
        SDL_LockMutex(app->lock);
        audio_pause(app->engine);
        SDL_UnlockMutex(app->lock);
        break;
    case UI_ACTION_RESUME:
        SDL_LockMutex(app->lock);
        audio_resume(app->engine);
        SDL_UnlockMutex(app->lock);
        break;
    case UI_ACTION_BROWSE:
#if defined(__ANDROID__)
        ui_set_status(app->ui, "Use Folder to pick a shared recordings folder");
#else
        open_directory(storage_display());
#endif
        break;
    case UI_ACTION_DELETE:
        handle_delete(app);
        break;
    case UI_ACTION_CYCLE_INPUT:
        /* Changing the capture device mid-take would silently change the
         * WAV's source; refuse while recording (A1). */
        if (audio_state(app->engine) == AUDIO_STATE_RECORDING) {
            ui_set_error(app->ui, "Cannot change input while recording");
            break;
        }
        cycle_input(app);
        break;
    case UI_ACTION_CHOOSE_FOLDER:
        /* The recording destination must stay fixed for the whole take (A1). */
        if (audio_state(app->engine) == AUDIO_STATE_RECORDING) {
            ui_set_error(app->ui, "Cannot change folder while recording");
            break;
        }
        handle_folder(app);
        break;
    case UI_ACTION_ABOUT:
        show_about(app->window);
        break;
    case UI_ACTION_QUIT:
        /* A single finalizer: any live take is finalized once before the
         * engine tears down, so exit and Stop share one contract (A3). */
        finalize_take(app, false);
        break;
    case UI_ACTION_NONE:
    default:
        break;
    }
}

/* WILL_ENTER_BACKGROUND arrives on the Android UI thread, so serialize with
 * the main loop and finalize an in-flight take before the process sleeps.
 * Same contract as Stop/Quit: exactly one finalization, and the "saved
 * before background" banner is only shown when the take actually committed
 * (A3). */
static bool event_watch(void *userdata, SDL_Event *e)
{
    App *app = userdata;
    if (e->type == SDL_EVENT_WILL_ENTER_BACKGROUND) {
        SDL_LockMutex(app->lock);
        bool was_recording = audio_state(app->engine) == AUDIO_STATE_RECORDING;
        SDL_UnlockMutex(app->lock);
        if (was_recording) {
            bool committed = finalize_take(app, false);
            SDL_LockMutex(app->lock);
            if (committed && app->rec_name[0] != '\0' && !app->background_stopped) {
                snprintf(app->background_name, sizeof(app->background_name), "%s",
                         app->rec_name);
                app->background_stopped = true;
            }
            SDL_UnlockMutex(app->lock);
        }
        SDL_LockMutex(app->lock);
        audio_stop_playback(app->engine);
        SDL_UnlockMutex(app->lock);
    }
    return true;
}

static bool g_presentation_set;
static int g_last_canvas_h;

static void clear_presentation_cache(void)
{
    /* A new renderer (activity recreation) has no logical presentation set,
     * even if the canvas height matches the previous renderer (B2). */
    g_presentation_set = false;
    g_last_canvas_h = -1;
}
#if defined(__ANDROID__)
/* Set once a folder pick has been observed, so the loop can end after the
 * picker result lands and the activity is gone. */
static bool g_picker_seen;
/* When the picker is gone and no result ever arrives (cancel path), give up
 * after this long instead of leaving the native loop running forever. */
static uint64_t g_activity_gone_since;
#define ACTIVITY_GONE_TIMEOUT_MS 60000
#endif

/* The manifest locks the activity to landscape, so the UI always uses the
 * fixed landscape canvas.  Keep the logical presentation in sync with the
 * surface.  Cheap enough to call every frame. */
static void apply_ui_mode(SDL_Window *window, SDL_Renderer *renderer)
{
    if (window == NULL || renderer == NULL) {
        return;
    }
    int w = 0;
    int h = 0;
    SDL_GetWindowSize(window, &w, &h);
    if (w <= 0 || h <= 0) {
        return;
    }
    ui_set_portrait(false);
    int canvas_h = (int)ui_canvas_h();
    if (g_presentation_set && canvas_h == g_last_canvas_h) {
        return;
    }
    SDL_SetRenderLogicalPresentation(renderer, UI_LOGICAL_W, canvas_h,
                                     SDL_LOGICAL_PRESENTATION_LETTERBOX);
    g_presentation_set = true;
    g_last_canvas_h = canvas_h;
}

/* Engine process state.  On Android these globals live for the whole
 * Activity; on desktop main() owns the same create/start/stop sequence. */
static SDL_Mutex *g_push_lock;
static App g_app;
static bool g_created;
static bool g_smoke;
static bool g_running;
static bool g_stop_requested;
static bool g_paused;
static bool g_pause_handled;
static int g_smoke_frames;

void engine_set_smoke(bool enabled)
{
    g_smoke = enabled;
}

static void push_lock(void)
{
    if (g_push_lock == NULL) {
        g_push_lock = SDL_CreateMutex();
    }
    if (g_push_lock != NULL) {
        SDL_LockMutex(g_push_lock);
    }
}

static void push_unlock(void)
{
    if (g_push_lock != NULL) {
        SDL_UnlockMutex(g_push_lock);
    }
}

static void apply_pending_folder(void)
{
#if defined(__ANDROID__)
    char *uri = NULL;
    if (!android_storage_take_pending_folder(&uri) || uri == NULL) {
        return;
    }
    char err[256];
    bool ok = storage_set_location(uri, storage_is_saf(uri), err, sizeof(err));
    free(uri);
#else
    int poll = storage_poll_folder();
    if (poll == 0) {
        return; /* dialog still open */
    }
    if (poll < 0) {
        return; /* canceled: keep the current folder and list silently */
    }
    char err[256];
    bool ok = storage_apply_pending_folder();
    snprintf(err, sizeof(err), "Folder selection failed");
#endif
    if (!ok) {
        ui_set_error(g_app.ui, err);
    } else {
        refresh_files(&g_app);
        g_app.model.selected = g_app.list.count > 0 ? 0 : -1;
        ui_set_status(g_app.ui, "Recordings folder changed");
    }
}

int engine_create(int width, int height)
{
    if (g_created) {
        return 0;
    }
    memset(&g_app, 0, sizeof(g_app));
    g_smoke_frames = 0;
    /* g_stop_requested is deliberately NOT cleared here: Java can call
     * nativeStop() before engine_create() finishes (activity destroy racing
     * SDL startup). A stop request must survive into the first frame (B2). */

    g_paused = false;
    g_running = false;
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "AngelSound",
                                 "Failed to initialize SDL.", NULL);
        return 1;
    }

    g_app.lock = SDL_CreateMutex();
    if (g_app.lock == NULL) {
        fprintf(stderr, "SDL_CreateMutex: %s\n", SDL_GetError());
        return 1;
    }

#if defined(__ANDROID__)
    /* Keep SDL's default block-on-pause behavior: SDL queues the enter-
     * background event and then blocks the SDL thread while pausing audio.
     * Our event watch finalizes the local take while the event is being
     * queued (the documented place to do lifecycle work). Forcing
     * BLOCK_ON_PAUSE=0 skips SDL's own audio pause and leaves the engine in
     * an inconsistent state on return to foreground (observed: window renders
     * but the activity never resumes). So do not override the hint. */
    int win_w = 1280;
    int win_h = 720;
    SDL_DisplayID display = SDL_GetPrimaryDisplay();
    const SDL_DisplayMode *mode =
        display != 0 ? SDL_GetCurrentDisplayMode(display) : NULL;
    if (mode != NULL) {
        win_w = mode->w;
        win_h = mode->h;
    }
    (void)width;
    (void)height;
#else
    int win_w = width > 0 ? width : 1080;
    int win_h = height > 0 ? height : 690;
#endif
    /* Android must NOT be resizable: SDL3's setOrientationBis() takes the
     * resizable branch and requests SCREEN_ORIENTATION_FULL_USER, which
     * overrides the manifest's landscape lock (observed on Android 13/MIUI:
     * the landscape canvas was letterboxed into a portrait window). Desktop
     * keeps RESIZABLE. */
#if defined(__ANDROID__)
    Uint32 window_flags = SDL_WINDOW_HIGH_PIXEL_DENSITY;
#else
    Uint32 window_flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#endif
    g_app.window = SDL_CreateWindow("AngelSound - pseudo-voice practice recorder",
                                    win_w, win_h, window_flags);
    if (g_app.window == NULL && !g_smoke) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    /* Each SDL renderer starts fresh: don't reuse the old renderer's
     * "presentation already set" flag (B2). */
    clear_presentation_cache();
    g_app.renderer =
        g_app.window != NULL ? SDL_CreateRenderer(g_app.window, NULL) : NULL;
    if (g_app.renderer != NULL) {
        SDL_SetRenderVSync(g_app.renderer, 1);
        apply_ui_mode(g_app.window, g_app.renderer);
    } else if (!g_smoke) {
        fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError());
        return 1;
    }
    if (g_smoke) {
        printf("smoke: video=%s renderer=%s\n",
               SDL_GetCurrentVideoDriver() != NULL ? SDL_GetCurrentVideoDriver() : "none",
               g_app.renderer != NULL ? "yes" : "no");
        fflush(stdout);
    }

    char err[256];
    if (!audio_init(&g_app.engine, err, sizeof(err))) {
        fprintf(stderr, "audio_init: %s\n", err);
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "AngelSound", err, g_app.window);
        return 1;
    }
    if (g_app.renderer != NULL &&
        !ui_create(g_app.window, g_app.renderer, &g_app.ui, err, sizeof(err))) {
        fprintf(stderr, "ui_create: %s\n", err);
        if (!g_smoke) {
            return 1;
        }
    }
    if (!storage_init(err, sizeof(err))) {
        fprintf(stderr, "storage_init: %s\n", err);
        if (!g_smoke) {
            return 1;
        }
    }

    practice_init(&g_app.practice);
    recordlist_init(&g_app.list);
    refresh_files(&g_app);
    g_app.model.selected = -1;
    if (g_app.list.count > 0) {
        g_app.model.selected = 0;
    }

    SDL_AddEventWatch(event_watch, &g_app);
    g_created = true;
    return 0;
}

void engine_request_stop(void)
{
    push_lock();
    g_stop_requested = true;
    push_unlock();
}

void engine_stop(void)
{
    if (!g_created) {
        return;
    }
    g_running = false;
    SDL_RemoveEventWatch(event_watch, &g_app);
    /* Finalize any take still live at teardown (window close, SDL_EVENT_QUIT
     * or Android native stop) through the same contract as Stop, so the WAV
     * is committed and counted exactly once and audio_shutdown never has to
     * guess (A3).  A no-op when the take was already finalized. */
    finalize_take(&g_app, false);
    audio_shutdown(g_app.engine);
    if (g_app.ui != NULL) {
        ui_destroy(g_app.ui);
    }
    recordlist_free(&g_app.list);
    free(g_app.names);
    g_app.names = NULL;
    g_app.names_cap = 0;
    storage_shutdown();
    if (g_app.renderer != NULL) {
        SDL_DestroyRenderer(g_app.renderer);
        clear_presentation_cache();
    }
    if (g_app.window != NULL) {
        SDL_DestroyWindow(g_app.window);
    }
    SDL_DestroyMutex(g_app.lock);
    SDL_Quit();
    memset(&g_app, 0, sizeof(g_app));
    g_created = false;
    g_paused = false;
    /* Clear the stop request now that this engine instance is fully torn
     * down, so a recreated Activity's fresh engine does not inherit a stale
     * stop and exit on its first frame (the "background then return shows a
     * dead window" failure). A stop that arrives before the *next*
     * engine_create still takes effect because create does not clear it. */
    g_stop_requested = false;
    if (g_push_lock != NULL) {
        SDL_DestroyMutex(g_push_lock);
        g_push_lock = NULL;
    }
}

void engine_pause(void)
{
    push_lock();
    g_paused = true;
    push_unlock();
}

void engine_resume(void)
{
    push_lock();
    g_paused = false;
    push_unlock();
}

void engine_set_folder(const char *uri_or_path)
{
    if (uri_or_path == NULL || *uri_or_path == '\0') {
        return;
    }
#if defined(__ANDROID__)
    /* Java persists the grant and passes the Uri directly.  Queue it for the
     * next engine frame so we never touch JNI off the SDL thread. */
    android_storage_queue_folder(uri_or_path);
#else
    storage_choose_folder_path(uri_or_path);
#endif
}

void engine_request_folder_picker(void)
{
#if defined(__ANDROID__)
    /* Java owns the picker.  This ROM destroys and recreates the Activity
     * around it; the engine stops cleanly on QUIT/destroy, the recreated
     * Activity starts a fresh SDL thread and engine, and settings.txt
     * restores the last folder. */
    android_storage_show_picker();
#else
    storage_choose_folder();
#endif
}

void engine_start(void)
{
    if (!g_created) {
        return;
    }
    g_running = true;
    while (g_running) {
        push_lock();
        bool stop_requested = g_stop_requested;
        bool paused_now = g_paused;
        push_unlock();
        if (stop_requested) {
            g_running = false;
            break;
        }
        if (paused_now && !g_pause_handled) {
            SDL_Event e;
            SDL_zero(e);
            e.type = SDL_EVENT_WILL_ENTER_BACKGROUND;
            event_watch(&g_app, &e);
            g_pause_handled = true;
        } else if (!paused_now) {
            g_pause_handled = false;
        }
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) {
                g_running = false;
                continue;
            }
#if SDL_VERSION_ATLEAST(3, 2, 0)
            if (e.type == SDL_EVENT_AUDIO_DEVICE_ADDED ||
                e.type == SDL_EVENT_AUDIO_DEVICE_REMOVED ||
                e.type == SDL_EVENT_AUDIO_DEVICE_FORMAT_CHANGED) {
                /* SDL keeps logical IDs for present devices. Re-enumerate;
                 * if the explicitly selected input vanished, finish the
                 * live take through the shared finalizer (B3). */
                SDL_LockMutex(g_app.lock);
                bool selected_lost = !audio_refresh_devices(g_app.engine);
                bool recording = audio_state(g_app.engine) == AUDIO_STATE_RECORDING;
                SDL_UnlockMutex(g_app.lock);
                refresh_input_label(&g_app);
                if (selected_lost && recording) {
                    finalize_take(&g_app, true);
                    ui_set_error(g_app.ui, "Recording input device was removed");
                }
                continue;
            }
#endif
            /* Sync the live audio state into the model before translating
             * this event, so actions derived from model.audio_state later in
             * the same batch cannot act on stale state (A1). */
            g_app.model.audio_state = audio_state(g_app.engine);
            UiAction action = g_app.ui != NULL ? ui_handle_event(g_app.ui, &e, &g_app.model)
                                                : UI_ACTION_NONE;
            if (action == UI_ACTION_QUIT) {
                g_running = false;
                /* Quit wins: drop any trailing events queued in this batch. */
                break;
            } else if (action != UI_ACTION_NONE) {
                handle_action(&g_app, action);
            }
        }
        push_lock();
        paused_now = g_paused;
        push_unlock();
        if (paused_now) {
            SDL_Delay(50);
            continue;
        }

        apply_pending_folder();

#if defined(__ANDROID__)
        if (g_app.permission_pending) {
            unsigned id = 0;
            bool granted = false;
            if (android_microphone_result_ready(&id, &granted)) {
                bool matches = id == g_app.permission_token;
                g_app.permission_pending = false;
                /* A result from a cancelled/expired request must not start
                 * a take, even if it arrives while a new request is active. */
                if (!matches) {
                    android_storage_take_microphone_result(&granted);
                } else if (granted) {
                    start_recording(&g_app);
                } else {
                    ui_set_error(g_app.ui, "Microphone permission denied");
                }
            }
        }
#endif

        if (g_app.background_stopped) {
            g_app.background_stopped = false;
            refresh_files(&g_app);
            g_app.model.selected = recordlist_find(&g_app.list, g_app.background_name);
            ui_set_status(g_app.ui, "Recording saved before going to background");
        }

        SDL_LockMutex(g_app.lock);
        audio_update(g_app.engine);
        SDL_UnlockMutex(g_app.lock);

        if (audio_state(g_app.engine) == AUDIO_STATE_RECORDING &&
            audio_recording_limited(g_app.engine)) {
            stop_recording(&g_app);
        }

        g_app.model.file_count = g_app.list.count;
        g_app.model.files = g_app.names;
        g_app.model.audio_state = audio_state(g_app.engine);
        uint64_t now = SDL_GetTicks();
        g_app.model.recording_ms =
            g_app.model.audio_state == AUDIO_STATE_RECORDING ? now - g_app.rec_start_ticks : 0;
        g_app.model.session_ms = practice_current_ms(&g_app.practice, now);
        g_app.model.last_take_ms = g_app.practice.last_take_ms;
        g_app.model.takes = g_app.practice.takes;
        snprintf(g_folder_label, sizeof(g_folder_label), "Folder: %s", storage_display());
        g_app.model.folder_label = g_folder_label;
        refresh_input_label(&g_app);
        g_app.model.input_label = g_input_label;
        if (practice_should_warn(&g_app.practice, now)) {
            practice_mark_warned(&g_app.practice);
            ui_set_status(g_app.ui, "You have practiced for 5+ minutes - take a break.");
        }
        g_app.model.practice_warn =
            practice_current_ms(&g_app.practice, now) >= PRACTICE_WARN_MS;

        if (g_app.ui != NULL && g_app.renderer != NULL) {
            apply_ui_mode(g_app.window, g_app.renderer);
            ui_render(g_app.ui, &g_app.model);
        }

        if (g_smoke && ++g_smoke_frames >= 5) {
            g_running = false;
        } else {
            SDL_Delay(10);
        }
    }
}

#if defined(__ANDROID__)
/* SDLActivity starts this on its SDL thread.  Java owns when the engine is
 * paused/resumed/stopped through the JNI hooks below; this function only keeps
 * the frame loop alive until Java asks it to stop. */
int SDL_main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    if (engine_create(0, 0) != 0) {
        return 1;
    }
    engine_start();
    engine_stop();
    return 0;
}

JNIEXPORT void JNICALL
Java_moe_aimo_angelsound_AngelSoundActivity_nativeSetFolder(JNIEnv *env, jclass clazz,
                                                             jstring folder)
{
    (void)clazz;
    const char *chars = folder != NULL ? (*env)->GetStringUTFChars(env, folder, NULL) : NULL;
    if (chars != NULL) {
        engine_set_folder(chars);
        (*env)->ReleaseStringUTFChars(env, folder, chars);
    }
}

JNIEXPORT void JNICALL
Java_moe_aimo_angelsound_AngelSoundActivity_nativeStop(JNIEnv *env, jclass clazz)
{
    (void)env;
    (void)clazz;
    engine_request_stop();
}

#endif /* __ANDROID__ */
