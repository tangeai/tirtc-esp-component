/* G.711 A-law (ITU-T G.711), 16-bit linear PCM <-> 8-bit codes. */
#pragma once
#include <stddef.h>
#include <stdint.h>

void g711_alaw_encode(const int16_t *pcm, uint8_t *alaw, size_t count);
void g711_alaw_decode(const uint8_t *alaw, int16_t *pcm, size_t count);
