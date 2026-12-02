#include "audio.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_format.h"

struct AudioEngine {
    SDL_AudioDeviceID *inputs;
    int input_count;
    int input_index; /* 0 = system default, 1..input_count = inputs[i-1] */

    SDL_AudioDeviceID rec_dev;
    SDL_AudioStream *rec_stream;
    WavWriter rec_wav;
    bool rec_wav_open;
    bool rec_limited;
    uint64_t rec_frames;
    int rec_bytes_per_frame;
    int rec_rate;
    int last_rec_rate;

    SDL_AudioDeviceID play_dev;
    SDL_AudioStream *play_stream;
    /* C1/C2: playback streams from the file in bounded chunks via a
     * WavReader instead of loading the whole data chunk into memory. */
    WavReader play_reader;
    bool play_reader_open;
    bool play_eof;
    bool play_flushed;
    size_t play_frame_bytes;

    AudioState state;
    /* First capture error (SDL stream error or WAV write failure) is latched;
     * the take is never reported as saved once this is set (A3). */
    bool rec_write_failed;
};

/* Test-only fault injection for the pause/resume contract (A1).  The flags
 * stay false in production builds; only the SDL dummy integration test sets
 * them to simulate SDL_PauseAudioDevice/ResumeAudioDevice failures without
 * wiring test failures into the production paths. */
static bool g_test_fail_pause;
static bool g_test_fail_resume;
static bool g_test_fail_rec_resume;

void audio_test_fail_next_pause(void)
{
    g_test_fail_pause = true;
}

void audio_test_fail_next_resume(void)
{
    g_test_fail_resume = true;
}

void audio_test_fail_next_recording_resume(void)
{
    g_test_fail_rec_resume = true;
}

/* WAV can store 8-bit unsigned PCM, 16/32-bit little-endian PCM, or 32-bit
 * float.  Anything else would need a conversion, which we deliberately avoid. */
static void close_recording(AudioEngine *a)
{
    if (a->rec_stream != NULL) {
        SDL_UnbindAudioStream(a->rec_stream);
        SDL_DestroyAudioStream(a->rec_stream);
        a->rec_stream = NULL;
    }
    if (a->rec_dev != 0) {
        SDL_CloseAudioDevice(a->rec_dev);
        a->rec_dev = 0;
    }
    if (a->rec_wav_open) {
        /* Close any WAV left open by a failed start or an unexpected state;
         * ownership of the file belongs to the recording, not to the state
         * flag alone. */
        wav_writer_close(&a->rec_wav);
        a->rec_wav_open = false;
    }
    a->state = AUDIO_STATE_IDLE;
}

static void close_playback(AudioEngine *a)
{
    if (a->play_stream != NULL) {
        SDL_UnbindAudioStream(a->play_stream);
        SDL_DestroyAudioStream(a->play_stream);
        a->play_stream = NULL;
    }
    if (a->play_dev != 0) {
        SDL_CloseAudioDevice(a->play_dev);
        a->play_dev = 0;
    }
    if (a->play_reader_open) {
        wav_reader_close(&a->play_reader);
        a->play_reader_open = false;
    }
    a->play_eof = false;
    a->play_flushed = false;
    a->state = AUDIO_STATE_IDLE;
}

/* Drain whatever the capture stream has produced into the WAV file.
 * SDL distinguishes "nothing available" (0) from "stream error" (-1); a
 * failed read latches an error so the take is never reported as saved. A
 * short fwrite also latches (A3): the file is already damaged, so a later
 * successful flush cannot turn it into a valid take. */
static void pump_recording(AudioEngine *a)
{
    if (a->rec_stream == NULL || !a->rec_wav_open || a->rec_write_failed) {
        return;
    }
    int avail = SDL_GetAudioStreamAvailable(a->rec_stream);
    if (avail < 0) {
        a->rec_write_failed = true;
        return;
    }
    while (avail > 0) {
        uint8_t buf[8192];
        int len = avail < (int)sizeof(buf) ? avail : (int)sizeof(buf);
        int got = SDL_GetAudioStreamData(a->rec_stream, buf, len);
        if (got < 0) {
            a->rec_write_failed = true; /* device/stream error, not "empty" */
            return;
        }
        if (got == 0) {
            break;
        }
        if (!wav_writer_write(&a->rec_wav, buf, (size_t)got)) {
            if (a->rec_wav.limit_reached) {
                /* The take hit the RIFF 4 GB limit.  Stop writing; the frame
                 * loop sees audio_recording_limited() and finalizes the WAV
                 * so the truncated take is still valid. */
                a->rec_limited = true;
                break;
            }
            a->rec_write_failed = true; /* disk write failed: file is damaged */
            return;
        }
        a->rec_frames += (uint64_t)got / (uint64_t)a->rec_bytes_per_frame;
        avail -= got;
    }
}

bool audio_init(AudioEngine **out, char *err, size_t errcap)
{
    *out = NULL;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        snprintf(err, errcap, "SDL_InitSubSystem(AUDIO): %s", SDL_GetError());
        return false;
    }
    AudioEngine *a = calloc(1, sizeof(*a));
    if (a == NULL) {
        snprintf(err, errcap, "out of memory");
        return false;
    }
    a->input_index = 0;
    a->state = AUDIO_STATE_IDLE;
    int count = 0;
    a->inputs = SDL_GetAudioRecordingDevices(&count);
    a->input_count = a->inputs != NULL ? count : 0;
    *out = a;
    return true;
}

void audio_shutdown(AudioEngine *a)
{
    if (a == NULL) {
        return;
    }
    /* Release by ownership, not by state alone: a take that failed to
     * finalize still owns its device/stream/file until the members are
     * actually cleared (A1/A3). */
    if (a->state == AUDIO_STATE_RECORDING) {
        uint64_t frames = 0;
        char err[256];
        audio_stop_recording(a, &frames, err, sizeof(err));
    }
    if (a->play_stream != NULL || a->play_dev != 0) {
        close_playback(a);
    }
    if (a->rec_stream != NULL || a->rec_dev != 0 || a->rec_wav_open) {
        close_recording(a);
    }
    SDL_free(a->inputs);
    free(a);
}

int audio_input_choices(const AudioEngine *a)
{
    return a->input_count + 1;
}

int audio_selected_input(const AudioEngine *a)
{
    return a->input_index;
}

void audio_cycle_input(AudioEngine *a)
{
    a->input_index = (a->input_index + 1) % (a->input_count + 1);
}

bool audio_refresh_devices(AudioEngine *a)
{
    int count = 0;
    SDL_AudioDeviceID *devices = SDL_GetAudioRecordingDevices(&count);
    SDL_free(a->inputs);
    a->inputs = devices;
    a->input_count = devices != NULL ? count : 0;
    if (a->input_index == 0) {
        return true; /* system default always valid */
    }
    if (a->input_index > a->input_count) {
        a->input_index = 0;
        return false;
    }
    SDL_AudioDeviceID selected = a->inputs[a->input_index - 1];
    /* SDL preserves logical IDs for present devices; an unknown ID means
     * the explicit selection went away. */
    bool present = false;
    for (int i = 0; i < a->input_count; i++) {
        if (a->inputs[i] == selected) {
            present = true;
            break;
        }
    }
    if (!present) {
        a->input_index = 0;
    }
    return present;
}

void audio_input_name(const AudioEngine *a, int index, char *buf, size_t cap)
{
    if (index <= 0) {
        snprintf(buf, cap, "System default");
        return;
    }
    const char *name = NULL;
    if (a->inputs != NULL && index <= a->input_count) {
        name = SDL_GetAudioDeviceName(a->inputs[index - 1]);
    }
    snprintf(buf, cap, "%s", name != NULL ? name : "(unnamed device)");
}

AudioState audio_state(const AudioEngine *a)
{
    return a->state;
}

uint64_t audio_record_frames(const AudioEngine *a)
{
    return a->rec_frames;
}

int audio_record_rate(const AudioEngine *a)
{
    return a->last_rec_rate;
}

bool audio_recording_limited(const AudioEngine *a)
{
    return a->rec_limited;
}

bool audio_start_recording(AudioEngine *a, const char *path, char *err, size_t errcap)
{
    /* Capture is exclusive: only an IDLE engine can start a take.  Playing
     * or paused must never be able to steal the state away from a live
     * recording (A1). */
    if (a->state != AUDIO_STATE_IDLE) {
        snprintf(err, errcap, "engine is busy (%s)",
                 a->state == AUDIO_STATE_RECORDING ? "recording"
                   : a->state == AUDIO_STATE_PLAYING ? "playing" : "paused");
        return false;
    }

    SDL_AudioDeviceID want = SDL_AUDIO_DEVICE_DEFAULT_RECORDING;
    if (a->input_index > 0 && a->inputs != NULL && a->input_index <= a->input_count) {
        want = a->inputs[a->input_index - 1];
    }

    /* NULL spec = use the device's own format; no conversion on capture. */
    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(want, NULL);
    if (dev == 0) {
        snprintf(err, errcap, "open recording device: %s", SDL_GetError());
        return false;
    }

    SDL_AudioSpec spec;
    if (!SDL_GetAudioDeviceFormat(dev, &spec, NULL)) {
        snprintf(err, errcap, "read capture format: %s", SDL_GetError());
        SDL_CloseAudioDevice(dev);
        return false;
    }
    int bits = 0;
    bool is_float = false;
    if (!audio_format_supported((uint32_t)spec.format, spec.channels, spec.freq,
                                &bits, &is_float)) {
        snprintf(err, errcap,
                 "unsupported capture format (format=0x%x, %d ch, %d Hz)",
                 (unsigned)spec.format, spec.channels, spec.freq);
        SDL_CloseAudioDevice(dev);
        return false;
    }

    SDL_AudioStream *stream = SDL_CreateAudioStream(&spec, &spec);
    if (stream == NULL) {
        snprintf(err, errcap, "create capture stream: %s", SDL_GetError());
        SDL_CloseAudioDevice(dev);
        return false;
    }
    if (!SDL_BindAudioStream(dev, stream)) {
        snprintf(err, errcap, "bind capture stream: %s", SDL_GetError());
        SDL_DestroyAudioStream(stream);
        SDL_CloseAudioDevice(dev);
        return false;
    }

    WavWriter wav;
    if (!wav_writer_open_exclusive(&wav, path, (uint16_t)spec.channels, (uint32_t)spec.freq,
                                   (uint16_t)bits, is_float, err, errcap)) {
        SDL_UnbindAudioStream(stream);
        SDL_DestroyAudioStream(stream);
        SDL_CloseAudioDevice(dev);
        return false;
    }

    a->rec_dev = dev;
    a->rec_stream = stream;
    a->rec_wav = wav;
    a->rec_wav_open = true;
    a->rec_limited = false;
    a->rec_frames = 0;
    a->rec_bytes_per_frame = spec.channels * (bits / 8);
    a->rec_rate = spec.freq;
    a->last_rec_rate = spec.freq;
    a->state = AUDIO_STATE_RECORDING;

    /* Injection point: g_test_fail_rec_resume simulates a failed
     * SDL_ResumeAudioDevice (A1 fault-injection contract). */
    bool resumed = !g_test_fail_rec_resume && SDL_ResumeAudioDevice(dev);
    if (g_test_fail_rec_resume) {
        g_test_fail_rec_resume = false;
    }
    if (!resumed) {
        snprintf(err, errcap, "resume recording device: %s", SDL_GetError());
        /* close_recording releases the already-opened device, stream and
         * WAV file by ownership (A1). */
        close_recording(a);
        return false;
    }
    return true;
}

bool audio_stop_recording(AudioEngine *a, uint64_t *frames, char *err, size_t errcap)
{
    if (a->state != AUDIO_STATE_RECORDING) {
        snprintf(err, errcap, "not recording");
        return false;
    }
    SDL_PauseAudioDevice(a->rec_dev);
    pump_recording(a);
    bool ok = a->rec_wav_open ? wav_writer_close(&a->rec_wav) : false;
    if (a->rec_write_failed) {
        snprintf(err, errcap, "recording failed: capture stream or file write error");
    } else if (!ok) {
        snprintf(err, errcap, "finalize WAV failed");
    }
    uint64_t count = a->rec_frames;
    close_recording(a);
    if (frames != NULL) {
        *frames = count;
    }
    return ok && !a->rec_write_failed;
}

static SDL_AudioFormat wav_format_to_sdl_reader(const WavReader *r, char *err,
                                                size_t errcap)
{
    if (r->bits_per_sample == 8) {
        return SDL_AUDIO_U8;
    }
    if (r->bits_per_sample == 16) {
        return SDL_AUDIO_S16LE;
    }
    if (r->bits_per_sample == 32) {
        return r->is_float ? SDL_AUDIO_F32LE : SDL_AUDIO_S32LE;
    }
    snprintf(err, errcap, "unsupported sample width %u", r->bits_per_sample);
    return 0;
}

bool audio_play(AudioEngine *a, const char *path, char *err, size_t errcap)
{
    /* Playback is exclusive too: only IDLE may enter.  A live recording
     * must never be stolen away by a play request (A1). */
    if (a->state != AUDIO_STATE_IDLE) {
        snprintf(err, errcap, "engine is busy (%s)",
                 a->state == AUDIO_STATE_RECORDING ? "recording"
                   : a->state == AUDIO_STATE_PLAYING ? "playing" : "paused");
        return false;
    }
    WavReader reader;
    if (!wav_reader_open(&reader, path, err, errcap)) {
        return false;
    }
    SDL_AudioFormat src_fmt = wav_format_to_sdl_reader(&reader, err, errcap);
    if (src_fmt == 0) {
        wav_reader_close(&reader);
        return false;
    }
    SDL_AudioSpec src;
    src.format = src_fmt;
    src.channels = reader.channels;
    src.freq = (int)reader.sample_rate;

    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, NULL);
    if (dev == 0) {
        snprintf(err, errcap, "open playback device: %s", SDL_GetError());
        wav_reader_close(&reader);
        return false;
    }
    SDL_AudioSpec dst;
    if (!SDL_GetAudioDeviceFormat(dev, &dst, NULL)) {
        snprintf(err, errcap, "playback device format: %s", SDL_GetError());
        SDL_CloseAudioDevice(dev);
        wav_reader_close(&reader);
        return false;
    }

    SDL_AudioStream *stream = SDL_CreateAudioStream(&src, &dst);
    if (stream == NULL) {
        snprintf(err, errcap, "create playback stream: %s", SDL_GetError());
        SDL_CloseAudioDevice(dev);
        wav_reader_close(&reader);
        return false;
    }
    /* Feed in bounded chunks from audio_update by reading the file as we go
     * (C1/C2), so a take larger than RAM still plays. */
    a->play_reader = reader;
    a->play_reader_open = true;
    a->play_eof = false;
    a->play_flushed = false;
    a->play_frame_bytes = (size_t)reader.channels * (reader.bits_per_sample / 8);

    if (!SDL_BindAudioStream(dev, stream)) {
        snprintf(err, errcap, "bind playback stream: %s", SDL_GetError());
        SDL_DestroyAudioStream(stream);
        SDL_CloseAudioDevice(dev);
        wav_reader_close(&a->play_reader);
        a->play_reader_open = false;
        return false;
    }
    if (!SDL_ResumeAudioDevice(dev)) {
        snprintf(err, errcap, "resume playback device: %s", SDL_GetError());
        /* Release the locally opened resources; they are not yet owned by
         * the engine's members (A1). */
        SDL_UnbindAudioStream(stream);
        SDL_DestroyAudioStream(stream);
        SDL_CloseAudioDevice(dev);
        wav_reader_close(&a->play_reader);
        a->play_reader_open = false;
        return false;
    }

    a->play_dev = dev;
    a->play_stream = stream;
    a->state = AUDIO_STATE_PLAYING;
    return true;
}

void audio_pause(AudioEngine *a)
{
    /* A failed SDL pause must not leave the engine claiming PAUSED (A1).
     * The injection skips the real call, simulating a false return. */
    if (a->state != AUDIO_STATE_PLAYING) {
        return;
    }
    bool ok = !g_test_fail_pause && SDL_PauseAudioDevice(a->play_dev);
    g_test_fail_pause = false; /* one-shot injection */
    if (ok) {
        a->state = AUDIO_STATE_PAUSED;
    }
}

void audio_resume(AudioEngine *a)
{
    /* A failed SDL resume must not leave the engine claiming PLAYING (A1). */
    if (a->state != AUDIO_STATE_PAUSED) {
        return;
    }
    bool ok = !g_test_fail_resume && SDL_ResumeAudioDevice(a->play_dev);
    g_test_fail_resume = false; /* one-shot injection */
    if (ok) {
        a->state = AUDIO_STATE_PLAYING;
    }
}

void audio_stop_playback(AudioEngine *a)
{
    if (a->state == AUDIO_STATE_PLAYING || a->state == AUDIO_STATE_PAUSED) {
        SDL_PauseAudioDevice(a->play_dev);
        close_playback(a);
    }
}

void audio_update(AudioEngine *a)
{
    if (a->state == AUDIO_STATE_RECORDING) {
        pump_recording(a);
    } else if (a->state == AUDIO_STATE_PLAYING && a->play_stream != NULL) {
        /* Read the file in bounded chunks as we go, keeping the SDL queue
         * small and RAM flat regardless of take size (C1/C2). */
        const size_t chunk = 64u * 1024u;
        if (!a->play_eof) {
            if (SDL_GetAudioStreamQueued(a->play_stream) < (int)(chunk * 2)) {
                uint8_t buf[64 * 1024];
                int got = wav_reader_read(&a->play_reader, buf, chunk);
                if (got < 0) {
                    close_playback(a); /* read error: stop, do not fake EOF */
                    return;
                }
                if (got == 0) {
                    a->play_eof = true; /* end of data */
                } else if (!SDL_PutAudioStreamData(a->play_stream, buf, got)) {
                    close_playback(a);
                    return;
                }
            }
        } else {
            if (!a->play_flushed) {
                /* Data exhausted: flush so SDL emits the final converted
                 * frames, then wait for the queue to drain before closing. */
                if (!SDL_FlushAudioStream(a->play_stream)) {
                    close_playback(a);
                    return;
                }
                a->play_flushed = true;
            } else if (SDL_GetAudioStreamQueued(a->play_stream) <= 0) {
                /* Queue drained after flush: SDL has handed everything to the
                 * backend. Hardware may still be playing the last period; we
                 * only promise delivery of the final period. */
                close_playback(a);
            }
        }
    }
}