// SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <cstddef>

namespace adv::bt {
enum class Mode { Off, Share, Find };
// The app task owns these calls. Time is monotonic milliseconds, modulo 2^32.
// Expiry keeps the final list for review. Leaving the page clears it via stop().
bool start(Mode mode, const uint8_t* own32, uint32_t now);
void tick(uint32_t now);
void stop();
Mode mode();
const char* error();
unsigned count();
bool result(unsigned index, char* key44, int& rssi);
unsigned secondsLeft(uint32_t now);
uint32_t freeHeap();
uint32_t largestBlock();
// Three nonconnectable broadcasts carry one public key. Compare all 11 groups.
constexpr unsigned partCount = 3, payloadSize = 13, advertisementSize = 31;
bool fragment(const uint8_t* key32, unsigned part, uint8_t* out13);
bool advertisement(const uint8_t* key32, unsigned part, uint8_t* out31);
const uint8_t* payloadFromAdvertisement(const uint8_t* data, size_t length);
bool receive(const uint8_t* payload, size_t length, int rssi, uint32_t now);
}
