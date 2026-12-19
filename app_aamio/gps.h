// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>

namespace adv::gps {

// The factory GPS or LoRaChat app must already have initialized the Cap.
bool available();
// Capture one fresh fix for review. A 32-byte buffer is sufficient.
// Only send the reviewed text after explicit confirmation by the user.
bool position(char* out, std::size_t size);

}  // namespace adv::gps
