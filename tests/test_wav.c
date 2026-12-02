/* POSIX fseeko for 64-bit offsets under -std=c11 (not ISO C). */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wav.h"

/* 64-bit file positioning for the sparse-file test (Windows long is 32-bit). */
#if defined(_WIN32)
#define TEST_FSEEK(fp, off, whence) _fseeki64((fp), (long long)(off), (whence))
#else
#define TEST_FSEEK(fp, off, whence) fseeko((fp), (off_t)(off), (whence))
#endif

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static unsigned rd32(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) |
           ((unsigned)p[3] << 24);
}

static unsigned rd16(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

static void put16(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)(v & 0xff);
    p[1] = (unsigned char)((v >> 8) & 0xff);
}

static void put32(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)(v & 0xff);
    p[1] = (unsigned char)((v >> 8) & 0xff);
    p[2] = (unsigned char)((v >> 16) & 0xff);
    p[3] = (unsigned char)((v >> 24) & 0xff);
}

static bool write_bytes(const char *path, const unsigned char *data, size_t len)
{
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        return false;
    }
    bool ok = fwrite(data, 1, len, f) == len;
    fclose(f);
    return ok;
}

static long file_size(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fclose(f);
    return n;
}

int main(void)
{
    unsigned char hdr[WAV_HEADER_SIZE];
    char err[256] = { 0 };
    const char *path = "test_wav_tmp.wav";

    wav_format_header(hdr, 0, 1, 44100, 16, false);
    CHECK(memcmp(hdr, "RIFF", 4) == 0);
    CHECK(memcmp(hdr + 8, "WAVE", 4) == 0);
    CHECK(memcmp(hdr + 12, "fmt ", 4) == 0);
    CHECK(rd32(hdr + 4) == 36);
    CHECK(rd16(hdr + 20) == 1);       /* PCM */
    CHECK(rd16(hdr + 22) == 1);       /* mono */
    CHECK(rd32(hdr + 24) == 44100);   /* sample rate */
    CHECK(rd32(hdr + 28) == 88200);   /* byte rate */
    CHECK(rd16(hdr + 32) == 2);       /* block align */
    CHECK(rd16(hdr + 34) == 16);      /* bits */
    CHECK(memcmp(hdr + 36, "data", 4) == 0);
    CHECK(rd32(hdr + 40) == 0);

    wav_format_header(hdr, 8, 2, 48000, 32, true);
    CHECK(rd16(hdr + 20) == 3);       /* IEEE float */
    CHECK(rd32(hdr + 4) == 44);
    CHECK(rd32(hdr + 28) == 48000u * 8u);
    CHECK(rd16(hdr + 32) == 8);
    CHECK(rd32(hdr + 40) == 8);

    /* writer round-trip */
    remove(path);
    WavWriter w;
    CHECK(wav_writer_open(&w, path, 1, 44100, 16, false, err, sizeof(err)));
    const unsigned char samples[8] = { 0, 0, 1, 0, 0xff, 0x7f, 0, 0 };
    CHECK(wav_writer_write(&w, samples, sizeof(samples)));
    CHECK(wav_writer_close(&w));
    CHECK(file_size(path) == WAV_HEADER_SIZE + (long)sizeof(samples));

    WavAudio a;
    CHECK(wav_read(path, &a, err, sizeof(err)));
    CHECK(a.data_bytes == sizeof(samples));
    CHECK(a.channels == 1);
    CHECK(a.sample_rate == 44100);
    CHECK(a.bits_per_sample == 16);
    CHECK(!a.is_float);
    CHECK(a.data != NULL && memcmp(a.data, samples, sizeof(samples)) == 0);
    wav_audio_free(&a);
    CHECK(a.data == NULL);
    remove(path);

    /* unsupported / malformed input is rejected, not crashed on */
    FILE *bad = fopen(path, "wb");
    CHECK(bad != NULL);
    if (bad != NULL) {
        fputs("not a wav", bad);
        fclose(bad);
    }
    CHECK(!wav_read(path, &a, err, sizeof(err)));
    remove(path);

    /* header-only recording (what a zero-length take looks like) is valid */
    WavWriter w2;
    CHECK(wav_writer_open(&w2, path, 1, 44100, 16, false, err, sizeof(err)));
    CHECK(wav_writer_close(&w2));
    CHECK(wav_read(path, &a, err, sizeof(err)));
    CHECK(a.data_bytes == 0);
    wav_audio_free(&a);
    remove(path);

    /* WAVE_FORMAT_EXTENSIBLE with a PCM SubFormat (standard KSDATAFORMAT
     * PCM GUID, previously the fixture left all but the first 2 bytes 0). */
    unsigned char ext[70];
    memset(ext, 0, sizeof(ext));
    memcpy(ext, "RIFF", 4);
    put32(ext + 4, (unsigned)sizeof(ext) - 8);
    memcpy(ext + 8, "WAVE", 4);
    memcpy(ext + 12, "fmt ", 4);
    put32(ext + 16, 40);
    put16(ext + 20, 0xFFFE);
    put16(ext + 22, 1);
    put32(ext + 24, 44100);
    put32(ext + 28, 88200);
    put16(ext + 32, 2);
    put16(ext + 34, 16);
    put16(ext + 36, 22); /* cbSize */
    put16(ext + 38, 16); /* valid bits */
    put32(ext + 40, 0);  /* channel mask */
    /* KSDATAFORMAT_SUBTYPE_PCM = {00000001-0000-0010-8000-00AA00389B71} */
    {
        static const unsigned char pcm_guid[16] = {
            0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
            0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71
        };
        memcpy(ext + 44, pcm_guid, sizeof(pcm_guid));
    }
    memcpy(ext + 60, "data", 4);
    put32(ext + 64, 2);
    ext[68] = 1;
    ext[69] = 2;
    CHECK(write_bytes(path, ext, sizeof(ext)));
    CHECK(wav_read(path, &a, err, sizeof(err)));
    CHECK(a.channels == 1);
    CHECK(a.sample_rate == 44100);
    CHECK(a.bits_per_sample == 16);
    CHECK(a.data_bytes == 2);
    wav_audio_free(&a);
    remove(path);

    /* 32-bit float round-trip */
    WavWriter wf;
    CHECK(wav_writer_open(&wf, path, 1, 48000, 32, true, err, sizeof(err)));
    const unsigned char floats[8] = { 0, 0, 0x80, 0x3f, 0, 0, 0, 0xbf };
    CHECK(wav_writer_write(&wf, floats, sizeof(floats)));
    CHECK(wav_writer_close(&wf));
    CHECK(wav_read(path, &a, err, sizeof(err)));
    CHECK(a.bits_per_sample == 32);
    CHECK(a.is_float);
    CHECK(a.data_bytes == sizeof(floats));
    wav_audio_free(&a);
    remove(path);

    /* 24-bit PCM has no SDL/WAV path here and must be rejected */
    unsigned char pcm24[47];
    memset(pcm24, 0, sizeof(pcm24));
    memcpy(pcm24, "RIFF", 4);
    put32(pcm24 + 4, 39);
    memcpy(pcm24 + 8, "WAVE", 4);
    memcpy(pcm24 + 12, "fmt ", 4);
    put32(pcm24 + 16, 16);
    put16(pcm24 + 20, 1);
    put16(pcm24 + 22, 1);
    put32(pcm24 + 24, 44100);
    put32(pcm24 + 28, 132300);
    put16(pcm24 + 32, 3);
    put16(pcm24 + 34, 24);
    memcpy(pcm24 + 36, "data", 4);
    put32(pcm24 + 40, 3);
    CHECK(write_bytes(path, pcm24, sizeof(pcm24)));
    CHECK(!wav_read(path, &a, err, sizeof(err)));
    remove(path);

    /* a data chunk that claims more bytes than the file holds is clamped */
    unsigned char short_data[48];
    memset(short_data, 0, sizeof(short_data));
    memcpy(short_data, "RIFF", 4);
    put32(short_data + 4, 40);
    memcpy(short_data + 8, "WAVE", 4);
    memcpy(short_data + 12, "fmt ", 4);
    put32(short_data + 16, 16);
    put16(short_data + 20, 1);
    put16(short_data + 22, 1);
    put32(short_data + 24, 44100);
    put32(short_data + 28, 88200);
    put16(short_data + 32, 2);
    put16(short_data + 34, 16);
    memcpy(short_data + 36, "data", 4);
    put32(short_data + 40, 100);
    CHECK(write_bytes(path, short_data, sizeof(short_data)));
    CHECK(wav_read(path, &a, err, sizeof(err)));
    CHECK(a.data_bytes == 4);
    wav_audio_free(&a);
    remove(path);

    /* a data chunk whose declared size wraps the 32-bit body+size sum (here
     * 44 + 0xfffffff8 = 36) must not slip past the bound check and make the
     * reader copy gigabytes out of a 48-byte buffer */
    unsigned char wrap_data[48];
    memset(wrap_data, 0, sizeof(wrap_data));
    memcpy(wrap_data, "RIFF", 4);
    put32(wrap_data + 4, 40);
    memcpy(wrap_data + 8, "WAVE", 4);
    memcpy(wrap_data + 12, "fmt ", 4);
    put32(wrap_data + 16, 16);
    put16(wrap_data + 20, 1);
    put16(wrap_data + 22, 1);
    put32(wrap_data + 24, 44100);
    put32(wrap_data + 28, 88200);
    put16(wrap_data + 32, 2);
    put16(wrap_data + 34, 16);
    memcpy(wrap_data + 36, "data", 4);
    put32(wrap_data + 40, 0xfffffff8u);
    CHECK(write_bytes(path, wrap_data, sizeof(wrap_data)));
    CHECK(wav_read(path, &a, err, sizeof(err)));
    CHECK(a.data_bytes == 4); /* clamped to the 4 real bytes, not wrapped */
    wav_audio_free(&a);
    remove(path);

    /* a write that would push the RIFF 32-bit data length past its limit is
     * refused (limit_reached), not wrapped into a wrong header length */
    WavWriter wl;
    CHECK(wav_writer_open(&wl, path, 1, 44100, 16, false, err, sizeof(err)));
    CHECK(!wl.limit_reached);
    wl.data_bytes = UINT32_MAX - 36u; /* one byte short of the limit */
    CHECK(!wav_writer_write(&wl, "x", 2)); /* would exceed */
    CHECK(wl.limit_reached);
    CHECK(wl.data_bytes == UINT32_MAX - 36u); /* refused write left it alone */
    CHECK(wav_writer_close(&wl)); /* the header still describes a valid file */
    remove(path);

    /* a write that lands exactly on the limit is allowed */
    WavWriter wl2;
    CHECK(wav_writer_open(&wl2, path, 1, 44100, 16, false, err, sizeof(err)));
    wl2.data_bytes = UINT32_MAX - 36u - 1u;
    CHECK(wav_writer_write(&wl2, "x", 1)); /* lands exactly on the limit */
    CHECK(!wl2.limit_reached);
    CHECK(wl2.data_bytes == UINT32_MAX - 36u);
    CHECK(wav_writer_close(&wl2));
    remove(path);

    /* Exclusive open (A2): a stale file at the staged path is never
     * truncated. */
    CHECK(write_bytes(path, (const unsigned char *)"keep", 4));
    {
        WavWriter wex;
        char ex_err[256] = { 0 };
        CHECK(!wav_writer_open_exclusive(&wex, path, 1, 44100, 16, false,
                                         ex_err, sizeof(ex_err)));
        CHECK(strstr(ex_err, "cannot create") != NULL);
        FILE *f = fopen(path, "rb");
        CHECK(f != NULL);
        if (f != NULL) {
            char buf[8] = { 0 };
            CHECK(fread(buf, 1, 4, f) == 4);
            CHECK(memcmp(buf, "keep", 4) == 0);
            fclose(f);
        }
    }
    remove(path);

    /* A short write latches the error: a later successful write and the
     * final close must not turn the damaged file into a saved take (A3). */
    {
        WavWriter wf;
        CHECK(wav_writer_open(&wf, path, 1, 44100, 16, false, err, sizeof(err)));
        wav_test_fail_next_write();
        CHECK(!wav_writer_write(&wf, "abcd", 4));   /* short write */
        CHECK(wf.write_failed);
        CHECK(!wav_writer_write(&wf, "xy", 2));     /* later write refused */
        CHECK(!wav_writer_close(&wf));              /* not a valid take */
    }
    remove(path);

    /* C1: bytes beyond RIFF size are not audio even if present on disk. */
    unsigned char outside[52];
    memset(outside, 0, sizeof(outside));
    memcpy(outside, "RIFF", 4);
    put32(outside + 4, 36); /* RIFF ends at 44 */
    memcpy(outside + 8, "WAVE", 4);
    memcpy(outside + 12, "fmt ", 4);
    put32(outside + 16, 16);
    put16(outside + 20, 1);
    put16(outside + 22, 1);
    put32(outside + 24, 44100);
    put32(outside + 28, 88200);
    put16(outside + 32, 2);
    put16(outside + 34, 16);
    memcpy(outside + 36, "data", 4);
    put32(outside + 40, 0);
    outside[44] = 0x11; outside[45] = 0x22; /* outside RIFF */
    outside[46] = 0x33; outside[47] = 0x44;
    CHECK(write_bytes(path, outside, sizeof(outside)));
    CHECK(wav_read(path, &a, err, sizeof(err)));
    CHECK(a.data_bytes == 0); /* trailing bytes excluded */
    wav_audio_free(&a);
    remove(path);

    /* C1: declared data length not frame-aligned is rejected. */
    unsigned char unaligned[48];
    memset(unaligned, 0, sizeof(unaligned));
    memcpy(unaligned, "RIFF", 4);
    put32(unaligned + 4, 40);
    memcpy(unaligned + 8, "WAVE", 4);
    memcpy(unaligned + 12, "fmt ", 4);
    put32(unaligned + 16, 16);
    put16(unaligned + 20, 1);
    put16(unaligned + 22, 1);
    put32(unaligned + 24, 44100);
    put32(unaligned + 28, 88200);
    put16(unaligned + 32, 2);
    put16(unaligned + 34, 16);
    memcpy(unaligned + 36, "data", 4);
    put32(unaligned + 40, 3);
    CHECK(write_bytes(path, unaligned, sizeof(unaligned)));
    CHECK(!wav_read(path, &a, err, sizeof(err)));
    remove(path);

    /* C1: odd U8 data gets a RIFF pad byte on write (46-byte file). */
    {
        WavWriter wo;
        CHECK(wav_writer_open(&wo, path, 1, 44100, 8, false, err, sizeof(err)));
        CHECK(wav_writer_write(&wo, "Q", 1));
        CHECK(wav_writer_close(&wo));
        CHECK(file_size(path) == WAV_HEADER_SIZE + 2); /* data byte + RIFF pad */
        WavAudio u8;
        CHECK(wav_read(path, &u8, err, sizeof(err)));
        CHECK(u8.data_bytes == 1);
        wav_audio_free(&u8);
    }
    remove(path);

    /* C1/C2: streaming reader reads a large sparse file in bounded chunks
     * without loading it into memory. Build a 600 MiB (over the old 512 MiB
     * in-memory cap) sparse WAV: 44-byte header + ftruncate to data size. */
    {
        const uint64_t big_data = 600ull * 1024 * 1024;
        WavWriter bw;
        CHECK(wav_writer_open(&bw, path, 1, 44100, 16, false, err, sizeof(err)));
        CHECK(wav_writer_close(&bw)); /* 44-byte header, data_bytes=0 */
        /* Rewrite header to declare big_data and pad the file with a hole. */
        FILE *f = fopen(path, "r+b");
        CHECK(f != NULL);
        if (f != NULL) {
            unsigned char hdr[WAV_HEADER_SIZE];
            wav_format_header(hdr, (uint32_t)big_data, 1, 44100, 16, false);
            CHECK(fseek(f, 0, SEEK_SET) == 0);
            CHECK(fwrite(hdr, 1, WAV_HEADER_SIZE, f) == WAV_HEADER_SIZE);
            CHECK(TEST_FSEEK(f, (uint64_t)WAV_HEADER_SIZE + big_data - 1, SEEK_SET) == 0);
            CHECK(fputc(0, f) != EOF);
            fclose(f);
        }
        /* The in-memory reader rejects it (size cap) ... */
        WavAudio big;
        CHECK(!wav_read(path, &big, err, sizeof(err)));
        /* ... but the streaming reader opens it and hands out whole frames. */
        WavReader sr;
        CHECK(wav_reader_open(&sr, path, err, sizeof(err)));
        CHECK(sr.data_bytes == big_data);
        CHECK(sr.block_align == 2);
        unsigned char buf[4096];
        int n = wav_reader_read(&sr, buf, sizeof(buf));
        CHECK(n == (int)sizeof(buf)); /* whole frames, chunk-sized */
        uint64_t total = (uint64_t)n;
        while ((n = wav_reader_read(&sr, buf, sizeof(buf))) > 0) {
            total += (uint64_t)n;
            if (total > 8ull * 1024 * 1024) {
                break; /* sample the stream; don't read 600 MiB in a unit test */
            }
        }
        CHECK(total % 2 == 0); /* frame-aligned throughout */
        wav_reader_close(&sr);
    }
    remove(path);

    if (failures == 0) {
        printf("test_wav: PASS\n");
        return 0;
    }
    fprintf(stderr, "test_wav: %d failure(s)\n", failures);
    return 1;
}