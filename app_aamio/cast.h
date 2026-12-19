// SPDX-License-Identifier: MIT
#pragma once
#include <cstddef>
#include <cstdint>

namespace ircast {
// Single caller. Success means the local transmitter finished, never a receipt.
bool send(const uint8_t* data, size_t len, bool (*cancel)() = nullptr);
} // namespace ircast
