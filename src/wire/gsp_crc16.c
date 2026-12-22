#include "gsp/wire.h"

/* CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF). 32-byte nibble LUT, fast & tiny on MCU. */
static const uint16_t k_crc_nib[16] = {
    0x0000u, 0x1021u, 0x2042u, 0x3063u, 0x4084u, 0x50A5u, 0x60C6u, 0x70E7u,
    0x8108u, 0x9129u, 0xA14Au, 0xB16Bu, 0xC18Cu, 0xD1ADu, 0xE1CEu, 0xF1EFu
};

uint16_t gsp_crc16_update(uint16_t crc, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; i++) {
        uint8_t b = p[i];
        crc = (uint16_t)((crc << 4) ^ k_crc_nib[((crc >> 12) ^ (b >> 4)) & 0x0Fu]);
        crc = (uint16_t)((crc << 4) ^ k_crc_nib[((crc >> 12) ^ (b & 0x0Fu)) & 0x0Fu]);
    }
    return crc;
}

uint16_t gsp_crc16_ccitt(const void *data, size_t len)
{
    return gsp_crc16_update(0xFFFFu, data, len);
}
