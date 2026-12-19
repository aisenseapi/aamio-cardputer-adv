#include "aamio_qr.h"
#include <cstring>
#include <lgfx/utility/lgfx_qrcode.h>

bool aamio::makeQr(const char* text, uint8_t* modules, int* side) {
    if (!side) return false;
    *side = 0;
    if (!text || !modules) return false;
    const size_t n = strnlen(text, 65);
    if (!n || n > 64) return false;
    const uint8_t version = n <= 17 ? 1 : n <= 32 ? 2 : n <= 53 ? 3 : 4;
    constexpr uint8_t capacity[][4] = {
        {17,14,11,7}, {32,26,20,14}, {53,42,32,24}, {78,62,46,34}
    };
    uint8_t ecc = ECC_HIGH;
    while (ecc > ECC_LOW && n > capacity[version-1][ecc]) --ecc;
    QRCode qr{};
    uint8_t packed[(33*33+7)/8] = {};
    if (lgfx_qrcode_getBufferSize(version) > sizeof(packed) ||
        lgfx_qrcode_initText(&qr,packed,version,ecc,text) != 0 ||
        qr.size != 17+4*version) return false;
    // M5GFX stores row-major bits, MSB first, with no row padding.
    for (int i=0; i<qr.size*qr.size; ++i)
        modules[i] = (packed[i>>3] >> (7-(i&7))) & 1U;
    *side=qr.size;
    return true;
}
