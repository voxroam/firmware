/* Minimal WAV I/O for host tests/demos: 16-bit mono PCM only. Host-only (not core). */
#ifndef OMI_HOST_WAV_H
#define OMI_HOST_WAV_H

#include <stdint.h>
#include <stddef.h>

/* Write mono 16-bit PCM. Returns 0 on success, <0 on error. */
int omi_wav_write(const char *path, const int16_t *pcm, size_t samples, uint32_t rate);

/* Read mono 16-bit PCM into *pcm (malloc'd; caller frees). Returns sample count (>=0),
 * or <0 on error (not found, not PCM, not 16-bit, not mono). Does not resample or convert. */
long omi_wav_read(const char *path, int16_t **pcm, uint32_t *rate);

#endif /* OMI_HOST_WAV_H */
