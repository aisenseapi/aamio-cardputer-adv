#pragma once
#include <cstdint>
namespace aamio {
// Caller provides 33 x 33 bytes. Values are 0 for light and 1 for dark.
bool makeQr(const char* text, uint8_t* modules, int* side);
constexpr int zeroSide = 25;
// A 32-byte public key only. Caller provides zeroSide x zeroSide modules.
bool makeZeroQr(const uint8_t* publicKey, uint8_t* modules);
}
