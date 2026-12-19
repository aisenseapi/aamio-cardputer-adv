// SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>

// Experimental optical transport. An IR frame carries the original bytes,
// including any contact signature or Carry envelope fragment.
namespace optical {
constexpr unsigned carrier = 38000, capacity = 128, piece = 8;
constexpr unsigned header = 5, maxSymbols = 2 + 8 * (header + piece);
struct Symbol { uint16_t mark, space; };

inline uint16_t checksum(const uint8_t* data, size_t length)
{
    uint16_t sum = 0xffff;
    for (size_t i = 0; i < length; ++i) {
        sum ^= static_cast<uint16_t>(data[i]) << 8;
        for (int b = 0; b < 8; ++b)
            sum = (sum << 1) ^ ((sum & 0x8000) ? 0x1021 : 0);
    }
    return sum;
}

// Each burst has a leader, MSB-first pulse distance bits and an idle gap.
inline unsigned encode(const uint8_t* data, size_t size, unsigned index,
                       Symbol (&out)[maxSymbols])
{
    if (!data || !size || size > capacity || index >= (size + piece - 1) / piece) return 0;
    const uint16_t crc = checksum(data, size);
    uint8_t bytes[header + piece] = {0xb5, uint8_t(size), uint8_t(index),
                                     uint8_t(crc >> 8), uint8_t(crc)};
    const size_t left = size - index * piece;
    const size_t count = left < piece ? left : piece;
    std::memcpy(bytes + header, data + index * piece, count);
    unsigned n = 0;
    out[n++] = {3000, 1800};
    for (unsigned i = 0; i < header + count; ++i)
        for (int b = 7; b >= 0; --b)
            out[n++] = {600, uint16_t((bytes[i] & (1u << b)) ? 1400 : 600)};
    out[n++] = {600, 12000};
    return n;
}
} // namespace optical
