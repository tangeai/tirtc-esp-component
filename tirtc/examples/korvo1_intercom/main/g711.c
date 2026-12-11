/* G.711 A-law: 13-bit magnitude in eight segments, even bits inverted (0x55). */
#include "g711.h"

static uint8_t encode_one(int16_t sample)
{
    int value = sample >> 3; /* 13 significant bits */
    uint8_t mask;
    if (value >= 0) {
        mask = 0xD5;
    } else {
        mask = 0x55;
        value = -value - 1;
    }
    int segment = 0;
    while (segment < 8 && value > (0x20 << segment) - 1) ++segment; /* ends 0x1F, 0x3F ... 0xFFF */
    if (segment >= 8) return (uint8_t)(0x7F ^ mask);
    uint8_t code = (uint8_t)(segment << 4);
    code |= (uint8_t)((segment < 2 ? value >> 1 : value >> segment) & 0x0F);
    return code ^ mask;
}

static int16_t decode_one(uint8_t code)
{
    code ^= 0x55;
    int value = (code & 0x0F) << 4;
    const int segment = (code & 0x70) >> 4;
    if (segment == 0) {
        value += 8;
    } else {
        value += 0x108;
        if (segment > 1) value <<= segment - 1;
    }
    return (int16_t)((code & 0x80) ? value : -value);
}

void g711_alaw_encode(const int16_t *pcm, uint8_t *alaw, size_t count)
{
    for (size_t i = 0; i < count; ++i) alaw[i] = encode_one(pcm[i]);
}

void g711_alaw_decode(const uint8_t *alaw, int16_t *pcm, size_t count)
{
    for (size_t i = 0; i < count; ++i) pcm[i] = decode_one(alaw[i]);
}
