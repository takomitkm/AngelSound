/* POSIX APIs (fdopen/open) are not ISO C; request them before any header. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "wav.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#define WAV_READ_MAX_BYTES (512u * 1024 * 1024)

/* Test-only short-write injection; never set by production code. */
static bool g_test_short_write;

void wav_test_fail_next_write(void)
{
    g_test_short_write = true;
}

/* SDL hands us UTF-8 paths on every platform.  On Windows the C runtime's
 * narrow fopen() interprets bytes through the ANSI code page, which breaks
 * non-ASCII directory names, so open through the wide API there.  The WAV
 * computation itself stays plain C and SDL-free. */
static FILE *wav_open_utf8(const char *path, const char *mode)
{
#if defined(_WIN32)
    wchar_t wpath[1024];
    wchar_t wmode[8];
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath,
                            (int)(sizeof(wpath) / sizeof(wpath[0]))) <= 0) {
        return NULL;
    }
    if (MultiByteToWideChar(CP_UTF8, 0, mode, -1, wmode,
                            (int)(sizeof(wmode) / sizeof(wmode[0]))) <= 0) {
        return NULL;
    }
    return _wfopen(wpath, wmode);
#else
    return fopen(path, mode);
#endif
}

static void set_err(char *err, size_t cap, const char *fmt, ...)
{
    if (err == NULL || cap == 0) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, cap, fmt, ap);
    va_end(ap);
}

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xff);
    p[1] = (uint8_t)((v >> 8) & 0xff);
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xff);
    p[1] = (uint8_t)((v >> 8) & 0xff);
    p[2] = (uint8_t)((v >> 16) & 0xff);
    p[3] = (uint8_t)((v >> 24) & 0xff);
}

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

void wav_format_header(uint8_t header[WAV_HEADER_SIZE], uint32_t data_bytes,
                       uint16_t channels, uint32_t sample_rate,
                       uint16_t bits_per_sample, bool is_float)
{
    uint16_t block_align = (uint16_t)(channels * bits_per_sample / 8);
    uint32_t byte_rate = sample_rate * block_align;
    uint16_t format_tag = is_float ? 3 : 1;

    memcpy(header, "RIFF", 4);
    put_u32(header + 4, 36 + data_bytes);
    memcpy(header + 8, "WAVE", 4);
    memcpy(header + 12, "fmt ", 4);
    put_u32(header + 16, 16);
    put_u16(header + 20, format_tag);
    put_u16(header + 22, channels);
    put_u32(header + 24, sample_rate);
    put_u32(header + 28, byte_rate);
    put_u16(header + 32, block_align);
    put_u16(header + 34, bits_per_sample);
    memcpy(header + 36, "data", 4);
    put_u32(header + 40, data_bytes);
}

bool wav_writer_open(WavWriter *w, const char *path, uint16_t channels,
                     uint32_t sample_rate, uint16_t bits_per_sample, bool is_float,
                     char *err, size_t errcap)
{
    memset(w, 0, sizeof(*w));
    w->channels = channels;
    w->sample_rate = sample_rate;
    w->bits_per_sample = bits_per_sample;
    w->is_float = is_float;

    w->fp = wav_open_utf8(path, "wb");
    if (w->fp == NULL) {
        set_err(err, errcap, "cannot open '%s'", path);
        return false;
    }

    uint8_t header[WAV_HEADER_SIZE];
    wav_format_header(header, 0, channels, sample_rate, bits_per_sample, is_float);
    if (fwrite(header, 1, WAV_HEADER_SIZE, w->fp) != WAV_HEADER_SIZE) {
        set_err(err, errcap, "cannot write WAV header to '%s'", path);
        fclose(w->fp);
        w->fp = NULL;
        return false;
    }
    return true;
}

/* Open with O_EXCL / CREATE_NEW so an existing file at the staging path is
 * never truncated (A2). */
static FILE *wav_open_exclusive(const char *path)
{
#if defined(_WIN32)
    wchar_t wpath[1024];
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath,
                            (int)(sizeof(wpath) / sizeof(wpath[0]))) <= 0) {
        return NULL;
    }
    HANDLE h = CreateFileW(wpath, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        return NULL;
    }
    int fd = _open_osfhandle((intptr_t)h, _O_WRONLY | _O_BINARY);
    if (fd < 0) {
        CloseHandle(h);
        return NULL;
    }
    return _fdopen(fd, "wb");
#else
    int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0644);
    if (fd < 0) {
        return NULL;
    }
    return fdopen(fd, "wb");
#endif
}

bool wav_writer_open_exclusive(WavWriter *w, const char *path, uint16_t channels,
                               uint32_t sample_rate, uint16_t bits_per_sample,
                               bool is_float, char *err, size_t errcap)
{
    memset(w, 0, sizeof(*w));
    w->channels = channels;
    w->sample_rate = sample_rate;
    w->bits_per_sample = bits_per_sample;
    w->is_float = is_float;

    w->fp = wav_open_exclusive(path);
    if (w->fp == NULL) {
        set_err(err, errcap, "cannot create '%s'", path);
        return false;
    }
    uint8_t header[WAV_HEADER_SIZE];
    wav_format_header(header, 0, channels, sample_rate, bits_per_sample, is_float);
    if (fwrite(header, 1, WAV_HEADER_SIZE, w->fp) != WAV_HEADER_SIZE) {
        set_err(err, errcap, "cannot write WAV header to '%s'", path);
        fclose(w->fp);
        w->fp = NULL;
        return false;
    }
    return true;
}

bool wav_writer_write(WavWriter *w, const void *data, size_t bytes)
{
    if (w->fp == NULL || bytes == 0 || w->write_failed) {
        return false;
    }
    /* A plain RIFF WAV stores its data length as a 32-bit field, and the
     * header reserves 36 bytes before it.  Refuse a write that would push
     * the count past that; accepting it would wrap and leave a header that
     * describes a file larger than what is actually on disk. */
    if ((uint64_t)bytes > (uint64_t)UINT32_MAX - 36u - w->data_bytes) {
        w->limit_reached = true;
        return false;
    }
    size_t to_write = g_test_short_write && bytes > 1 ? bytes - 1 : bytes;
    bool injected = g_test_short_write;
    g_test_short_write = false; /* one-shot */
    if (fwrite(data, 1, to_write, w->fp) != to_write) {
        w->write_failed = true; /* latched: this file is damaged */
        return false;
    }
    if (injected) {
        /* Simulated short write: the remaining byte was never stored. */
        w->write_failed = true;
        return false;
    }
    w->data_bytes += (uint32_t)bytes;
    return true;
}

bool wav_writer_close(WavWriter *w)
{
    if (w->fp == NULL) {
        return false;
    }
    if (w->write_failed) {
        /* The data stream already failed: closing the header cannot make
         * the file a valid take. Close the handle and report failure. */
        fclose(w->fp);
        w->fp = NULL;
        return false;
    }
    /* RIFF chunks are word-aligned: a 1-byte data chunk carries a pad byte. */
    if ((w->data_bytes & 1u) != 0) {
        static const uint8_t pad[1] = { 0 };
        if (fwrite(pad, 1, 1, w->fp) != 1) {
            fclose(w->fp);
            w->fp = NULL;
            return false;
        }
    }
    uint8_t header[WAV_HEADER_SIZE];
    wav_format_header(header, w->data_bytes, w->channels, w->sample_rate,
                      w->bits_per_sample, w->is_float);
    bool ok = fseek(w->fp, 0, SEEK_SET) == 0 &&
              fwrite(header, 1, WAV_HEADER_SIZE, w->fp) == WAV_HEADER_SIZE &&
              fflush(w->fp) == 0;
    ok &= fclose(w->fp) == 0;
    w->fp = NULL;
    return ok;
}

bool wav_read(const char *path, WavAudio *out, char *err, size_t errcap)
{
    memset(out, 0, sizeof(*out));

    FILE *fp = wav_open_utf8(path, "rb");
    if (fp == NULL) {
        set_err(err, errcap, "cannot open '%s'", path);
        return false;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        set_err(err, errcap, "cannot seek '%s'", path);
        fclose(fp);
        return false;
    }
    long file_size_long = ftell(fp);
    if (file_size_long < 44) {
        set_err(err, errcap, "'%s' is not a WAV file", path);
        fclose(fp);
        return false;
    }
    uint64_t file_size = (uint64_t)file_size_long;
    /* The RIFF declared size caps the logical container: bytes beyond
     * 8 + riffSize are not audio even when the file is longer (C1). */
    if (fseek(fp, 0, SEEK_SET) != 0) {
        set_err(err, errcap, "cannot seek '%s'", path);
        fclose(fp);
        return false;
    }
    uint8_t head[12];
    if (fread(head, 1, 12, fp) != 12 ||
        memcmp(head, "RIFF", 4) != 0 || memcmp(head + 8, "WAVE", 4) != 0) {
        set_err(err, errcap, "'%s' is not a WAV file", path);
        fclose(fp);
        return false;
    }
    uint64_t riff_end = 8u + (uint64_t)get_u32(head + 4);
    uint64_t container_end = riff_end < file_size ? riff_end : file_size;
    if (container_end < 12) {
        set_err(err, errcap, "'%s' has an invalid RIFF size", path);
        fclose(fp);
        return false;
    }

    uint16_t tag = 1, channels = 0, bits = 0;
    uint32_t rate = 0;
    uint64_t data_off = 0, data_bytes = 0;
    bool have_fmt = false, have_data = false, data_truncated = false;

    uint64_t off = 12;
    while (off + 8 <= container_end) {
        uint8_t chunk_head[8];
        if (fseek(fp, (long)off, SEEK_SET) != 0 ||
            fread(chunk_head, 1, 8, fp) != 8) {
            break;
        }
        uint32_t declared = get_u32(chunk_head + 4);
        uint64_t body = off + 8;
        if ((uint64_t)declared > container_end - body) {
            declared = (uint32_t)(container_end - body); /* truncated tail */
            data_truncated = true;
        }
        if (memcmp(chunk_head, "fmt ", 4) == 0 && declared >= 16) {
            uint8_t fmt[40];
            size_t want = declared < sizeof(fmt) ? (size_t)declared : sizeof(fmt);
            if (fread(fmt, 1, want, fp) != want) {
                break;
            }
            tag = get_u16(fmt);
            channels = get_u16(fmt + 2);
            rate = get_u32(fmt + 4);
            bits = get_u16(fmt + 14);
            if (tag == 0xFFFE) {
                if (declared < 40) {
                    set_err(err, errcap, "'%s' has a truncated extensible fmt chunk", path);
                    fclose(fp);
                    return false;
                }
                /* WAVEFORMATEXTENSIBLE: verify the standard PCM/Float GUID
                 * suffix and the cbSize field, then use the SubFormat tag. */
                if (get_u16(fmt + 16) != 22 ||
                    memcmp(fmt + 24, "\x01\x00\x00\x00\x00\x00\x10\x00\x80\x00\x00\xaa\x00\x38\x9b\x71",
                           16) != 0) {
                    set_err(err, errcap, "'%s' has an unsupported extensible GUID", path);
                    fclose(fp);
                    return false;
                }
                tag = get_u16(fmt + 24); /* first two GUID bytes: real tag */
            }
            have_fmt = true;
        } else if (memcmp(chunk_head, "data", 4) == 0) {
            data_off = body;
            data_bytes = declared;
            have_data = true;
        }
        off = body + declared + (declared & 1u);
    }

    if (!have_fmt || !have_data) {
        set_err(err, errcap, "'%s' has no fmt/data chunk", path);
        fclose(fp);
        return false;
    }
    bool is_float = tag == 3;
    if ((tag != 1 && tag != 3) || (is_float && bits != 32) ||
        (!is_float && bits != 8 && bits != 16 && bits != 32) ||
        channels < 1 || channels > 8 || rate < 1 || rate > 384000) {
        set_err(err, errcap, "'%s' uses an unsupported WAV format", path);
        fclose(fp);
        return false;
    }
    uint32_t block_align = (uint32_t)channels * (bits / 8);
    if (data_bytes > WAV_READ_MAX_BYTES || block_align == 0) {
        set_err(err, errcap, "'%s' is empty or too large", path);
        fclose(fp);
        return false;
    }
    if (data_truncated) {
        /* Physical truncation: keep only complete frames at the tail. */
        data_bytes -= data_bytes % block_align;
    } else if (data_bytes % block_align != 0) {
        /* Declared data length is not frame-aligned: reject rather than
         * feeding a partial frame to SDL (C1). */
        set_err(err, errcap, "'%s' has a non-frame-aligned data chunk", path);
        fclose(fp);
        return false;
    }

    uint8_t *pcm = malloc(data_bytes > 0 ? (size_t)data_bytes : 1);
    if (pcm == NULL) {
        set_err(err, errcap, "out of memory reading '%s'", path);
        fclose(fp);
        return false;
    }
    if (data_bytes > 0) {
        if (fseek(fp, (long)data_off, SEEK_SET) != 0 ||
            fread(pcm, 1, (size_t)data_bytes, fp) != (size_t)data_bytes) {
            free(pcm);
            set_err(err, errcap, "cannot read '%s'", path);
            fclose(fp);
            return false;
        }
    }
    fclose(fp);

    out->data = pcm;
    out->data_bytes = (uint32_t)data_bytes;
    out->channels = channels;
    out->sample_rate = rate;
    out->bits_per_sample = bits;
    out->is_float = is_float;
    return true;
}

void wav_audio_free(WavAudio *a)
{
    if (a != NULL) {
        free(a->data);
        memset(a, 0, sizeof(*a));
    }
}

/* Parse the container up to the point where a streaming reader can start.
 * Shared shape with wav_read but leaves the file positioned at data_off and
 * never allocates the PCM.  Rejects the same malformed cases. */
static bool parse_for_stream(FILE *fp, const char *path, uint64_t file_size,
                             uint16_t *out_channels, uint32_t *out_rate,
                             uint16_t *out_bits, bool *out_is_float,
                             uint64_t *out_data_off, uint64_t *out_data_bytes,
                             char *err, size_t errcap)
{
    uint8_t head[12];
    if (fseek(fp, 0, SEEK_SET) != 0 || fread(head, 1, 12, fp) != 12 ||
        memcmp(head, "RIFF", 4) != 0 || memcmp(head + 8, "WAVE", 4) != 0) {
        set_err(err, errcap, "'%s' is not a WAV file", path);
        return false;
    }
    uint64_t riff_end = 8u + (uint64_t)get_u32(head + 4);
    uint64_t container_end = riff_end < file_size ? riff_end : file_size;
    if (container_end < 12) {
        set_err(err, errcap, "'%s' has an invalid RIFF size", path);
        return false;
    }

    uint16_t tag = 1, channels = 0, bits = 0;
    uint32_t rate = 0;
    uint64_t data_off = 0, data_bytes = 0;
    bool have_fmt = false, have_data = false, data_truncated = false;

    uint64_t off = 12;
    while (off + 8 <= container_end) {
        uint8_t chunk_head[8];
        if (fseek(fp, (long)off, SEEK_SET) != 0 ||
            fread(chunk_head, 1, 8, fp) != 8) {
            break;
        }
        uint32_t declared = get_u32(chunk_head + 4);
        uint64_t body = off + 8;
        if ((uint64_t)declared > container_end - body) {
            declared = (uint32_t)(container_end - body);
            data_truncated = true;
        }
        if (memcmp(chunk_head, "fmt ", 4) == 0 && declared >= 16) {
            uint8_t fmt[40];
            size_t want = declared < sizeof(fmt) ? (size_t)declared : sizeof(fmt);
            if (fread(fmt, 1, want, fp) != want) {
                break;
            }
            tag = get_u16(fmt);
            channels = get_u16(fmt + 2);
            rate = get_u32(fmt + 4);
            bits = get_u16(fmt + 14);
            if (tag == 0xFFFE) {
                if (declared < 40 ||
                    get_u16(fmt + 16) != 22 ||
                    memcmp(fmt + 24, "\x01\x00\x00\x00\x00\x00\x10\x00\x80\x00\x00\xaa\x00\x38\x9b\x71",
                           16) != 0) {
                    set_err(err, errcap, "'%s' has an unsupported extensible fmt chunk", path);
                    return false;
                }
                tag = get_u16(fmt + 24);
            }
            have_fmt = true;
        } else if (memcmp(chunk_head, "data", 4) == 0) {
            data_off = body;
            data_bytes = declared;
            have_data = true;
        }
        off = body + declared + (declared & 1u);
    }

    if (!have_fmt || !have_data) {
        set_err(err, errcap, "'%s' has no fmt/data chunk", path);
        return false;
    }
    bool is_float = tag == 3;
    if ((tag != 1 && tag != 3) || (is_float && bits != 32) ||
        (!is_float && bits != 8 && bits != 16 && bits != 32) ||
        channels < 1 || channels > 8 || rate < 1 || rate > 384000) {
        set_err(err, errcap, "'%s' uses an unsupported WAV format", path);
        return false;
    }
    uint32_t block_align = (uint32_t)channels * (bits / 8);
    if (block_align == 0) {
        set_err(err, errcap, "'%s' has an invalid block alignment", path);
        return false;
    }
    if (data_truncated) {
        data_bytes -= data_bytes % block_align;
    } else if (data_bytes % block_align != 0) {
        set_err(err, errcap, "'%s' has a non-frame-aligned data chunk", path);
        return false;
    }

    *out_channels = channels;
    *out_rate = rate;
    *out_bits = bits;
    *out_is_float = is_float;
    *out_data_off = data_off;
    *out_data_bytes = data_bytes;
    return true;
}

bool wav_reader_open(WavReader *r, const char *path, char *err, size_t errcap)
{
    memset(r, 0, sizeof(*r));
    FILE *fp = wav_open_utf8(path, "rb");
    if (fp == NULL) {
        set_err(err, errcap, "cannot open '%s'", path);
        return false;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        set_err(err, errcap, "cannot seek '%s'", path);
        fclose(fp);
        return false;
    }
    long file_size_long = ftell(fp);
    if (file_size_long < 44) {
        set_err(err, errcap, "'%s' is not a WAV file", path);
        fclose(fp);
        return false;
    }
    if (!parse_for_stream(fp, path, (uint64_t)file_size_long, &r->channels,
                          &r->sample_rate, &r->bits_per_sample, &r->is_float,
                          &r->data_off, &r->data_bytes, err, errcap)) {
        fclose(fp);
        return false;
    }
    r->fp = fp;
    r->data_read = 0;
    r->block_align = (uint32_t)r->channels * (r->bits_per_sample / 8);
    if (fseek(fp, (long)r->data_off, SEEK_SET) != 0) {
        set_err(err, errcap, "cannot seek to data in '%s'", path);
        fclose(fp);
        r->fp = NULL;
        return false;
    }
    return true;
}

int wav_reader_read(WavReader *r, void *buf, size_t cap)
{
    if (r == NULL || r->fp == NULL || buf == NULL) {
        return -1;
    }
    if (r->data_read >= r->data_bytes) {
        return 0; /* EOF */
    }
    uint64_t remaining = r->data_bytes - r->data_read;
    size_t want = (uint64_t)cap < remaining ? cap : (size_t)remaining;
    /* Whole frames only. */
    want -= want % r->block_align;
    if (want == 0) {
        return 0;
    }
    size_t got = fread(buf, 1, want, r->fp);
    if (got != want) {
        return -1;
    }
    r->data_read += got;
    return (int)got;
}

void wav_reader_close(WavReader *r)
{
    if (r != NULL && r->fp != NULL) {
        fclose(r->fp);
        r->fp = NULL;
    }
}