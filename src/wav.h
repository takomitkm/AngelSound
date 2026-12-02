#ifndef ANGELSOUND_WAV_H
#define ANGELSOUND_WAV_H

/* Minimal PCM WAV reader/writer.  Kept free of SDL so the unit tests link
 * against plain C.  Recording writes whatever the capture device reports
 * (8/16/32-bit PCM or 32-bit float); reading also accepts those formats. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define WAV_HEADER_SIZE 44

typedef struct {
    FILE *fp;
    uint32_t data_bytes;
    /* Set when a write was refused because it would push the RIFF 32-bit
     * data length past UINT32_MAX - 36.  The file stays valid (truncated);
     * the caller decides whether that is an error or a hard stop. */
    bool limit_reached;
    /* Latched on the first failed write/flush: once set, close() reports
     * failure no matter what later header writes do, so a damaged file is
     * never reported as a saved take (A3). */
    bool write_failed;
    uint16_t channels;
    uint32_t sample_rate;
    uint16_t bits_per_sample;
    bool is_float;
} WavWriter;

typedef struct {
    uint8_t *data;
    uint32_t data_bytes;
    uint16_t channels;
    uint32_t sample_rate;
    uint16_t bits_per_sample;
    bool is_float;
} WavAudio;

void wav_format_header(uint8_t header[WAV_HEADER_SIZE], uint32_t data_bytes,
                       uint16_t channels, uint32_t sample_rate,
                       uint16_t bits_per_sample, bool is_float);

bool wav_writer_open(WavWriter *w, const char *path, uint16_t channels,
                     uint32_t sample_rate, uint16_t bits_per_sample, bool is_float,
                     char *err, size_t errcap);
/* Like wav_writer_open but creates the file exclusively (fails if the path
 * already exists), for a no-clobber staged take. */
bool wav_writer_open_exclusive(WavWriter *w, const char *path, uint16_t channels,
                              uint32_t sample_rate, uint16_t bits_per_sample,
                              bool is_float, char *err, size_t errcap);
bool wav_writer_write(WavWriter *w, const void *data, size_t bytes);
bool wav_writer_close(WavWriter *w);

bool wav_read(const char *path, WavAudio *out, char *err, size_t errcap);
void wav_audio_free(WavAudio *a);

/* Streaming reader (C1/C2): opens a WAV, exposes its format and lets the
 * caller pull PCM in bounded chunks instead of loading the whole data chunk
 * into memory.  Works for takes up to the RIFF 32-bit limit, not just the
 * 512 MiB in-memory cap. */
typedef struct {
    FILE *fp;
    uint64_t data_off;
    uint64_t data_bytes;   /* PCM bytes to read from data_off */
    uint64_t data_read;    /* bytes already handed out */
    uint16_t channels;
    uint32_t sample_rate;
    uint16_t bits_per_sample;
    bool is_float;
    uint32_t block_align;
} WavReader;

bool wav_reader_open(WavReader *r, const char *path, char *err, size_t errcap);
/* Read up to `cap` bytes; returns the count (0 at EOF), -1 on error.
 * Always returns whole frames. */
int wav_reader_read(WavReader *r, void *buf, size_t cap);
void wav_reader_close(WavReader *r);

/* Test-only: make the next wav_writer_write() report a short write (1 byte
 * of an N-byte request), so the latched-error contract can be verified
 * without a special filesystem. No effect on normal runs. */
void wav_test_fail_next_write(void);

#endif /* ANGELSOUND_WAV_H */