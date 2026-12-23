#include "aamio_qr.h"
#include <cstring>
#include <lgfx/utility/lgfx_qrcode.h>

namespace {
void unpack(const QRCode& qr, uint8_t* modules) {
    // M5GFX stores row-major bits, MSB first, with no row padding.
    for (int i=0; i<qr.size*qr.size; ++i)
        modules[i] = (qr.modules[i>>3] >> (7-(i&7))) & 1U;
}
}

bool aamio::makeQr(const char* text, uint8_t* modules, int* side) {
    if (!side) return false;
    *side = 0;
    if (!text || !modules) return false;
    const size_t n = strnlen(text, 79);
    if (!n || n > 78) return false;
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
    unpack(qr,modules);
    *side=qr.size;
    return true;
}

bool aamio::makeZeroQr(const uint8_t* publicKey, uint8_t* modules) {
    if (!publicKey || !modules) return false;
    constexpr uint8_t version=2;
    QRCode qr{};
    uint8_t packed[(zeroSide*zeroSide+7)/8] = {};
    // The encoder accepts a mutable pointer. Include all bytes, even zeros.
    uint8_t key[32];
    memcpy(key,publicKey,sizeof key);
    if (lgfx_qrcode_getBufferSize(version)>sizeof packed ||
        lgfx_qrcode_initBytes(&qr,packed,version,ECC_LOW,key,sizeof key)!=0 ||
        qr.size!=zeroSide) return false;
    unpack(qr,modules);
    return true;
}
