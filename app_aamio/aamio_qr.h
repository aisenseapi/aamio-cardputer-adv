#pragma once
#include <cstdint>
namespace aamio {
// Caller provides 33 x 33 bytes. Values are 0 for light and 1 for dark.
bool makeQr(const char* text, uint8_t* modules, int* side);
}
