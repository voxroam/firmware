#include "wav.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void put_u32le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static void put_u16le(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

static uint32_t get_u32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t get_u16le(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

int omi_wav_write(const char *path, const int16_t *pcm, size_t samples, uint32_t rate)
{
    if (path == NULL || pcm == NULL) {
        return -1;
    }
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        return -2;
    }

    uint32_t data_bytes = (uint32_t)(samples * sizeof(int16_t));
    uint8_t hdr[44];
    memcpy(hdr + 0, "RIFF", 4);
    put_u32le(hdr + 4, 36 + data_bytes);
    memcpy(hdr + 8, "WAVE", 4);
    memcpy(hdr + 12, "fmt ", 4);
    put_u32le(hdr + 16, 16);            /* PCM fmt chunk size */
    put_u16le(hdr + 20, 1);             /* audioFormat = PCM */
    put_u16le(hdr + 22, 1);             /* channels = mono */
    put_u32le(hdr + 24, rate);
    put_u32le(hdr + 28, rate * 2);      /* byteRate = rate * blockAlign */
    put_u16le(hdr + 32, 2);             /* blockAlign */
    put_u16le(hdr + 34, 16);            /* bitsPerSample */
    memcpy(hdr + 36, "data", 4);
    put_u32le(hdr + 40, data_bytes);

    int rc = 0;
    if (fwrite(hdr, 1, sizeof(hdr), f) != sizeof(hdr)) {
        rc = -3;
    } else if (fwrite(pcm, sizeof(int16_t), samples, f) != samples) {
        rc = -4;
    }
    fclose(f);
    return rc;
}

long omi_wav_read(const char *path, int16_t **pcm, uint32_t *rate)
{
    if (path == NULL || pcm == NULL || rate == NULL) {
        return -1;
    }
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return -2;
    }

    uint8_t riff[12];
    if (fread(riff, 1, 12, f) != 12 || memcmp(riff, "RIFF", 4) != 0 || memcmp(riff + 8, "WAVE", 4) != 0) {
        fclose(f);
        return -3;
    }

    uint16_t fmt = 0, channels = 0, bits = 0;
    uint32_t sample_rate = 0;
    int have_fmt = 0;

    uint8_t chdr[8];
    while (fread(chdr, 1, 8, f) == 8) {
        uint32_t csize = get_u32le(chdr + 4);
        if (memcmp(chdr, "fmt ", 4) == 0) {
            uint8_t fb[16];
            if (csize < 16 || fread(fb, 1, 16, f) != 16) {
                fclose(f);
                return -4;
            }
            fmt = get_u16le(fb + 0);
            channels = get_u16le(fb + 2);
            sample_rate = get_u32le(fb + 4);
            bits = get_u16le(fb + 14);
            have_fmt = 1;
            if (csize > 16) {
                fseek(f, (long)(csize - 16), SEEK_CUR);
            }
        } else if (memcmp(chdr, "data", 4) == 0) {
            if (!have_fmt || fmt != 1 || channels != 1 || bits != 16) {
                fclose(f);
                return -5;  /* only PCM 16-bit mono supported; no conversion */
            }
            size_t samples = csize / sizeof(int16_t);
            int16_t *buf = malloc(csize ? csize : sizeof(int16_t));
            if (buf == NULL) {
                fclose(f);
                return -6;
            }
            if (fread(buf, sizeof(int16_t), samples, f) != samples) {
                free(buf);
                fclose(f);
                return -7;
            }
            fclose(f);
            *pcm = buf;
            *rate = sample_rate;
            return (long)samples;
        } else {
            fseek(f, (long)csize, SEEK_CUR);  /* skip unknown chunk */
        }
    }

    fclose(f);
    return -8;  /* no data chunk */
}
