// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>

namespace adv::radio {

constexpr std::size_t maxText = 200;

// All calls belong to the UI task. Stop before switching to a Wi-Fi job.
bool start();
void stop();
int channel();  // 0 when unavailable

// Public ESP-NOW broadcast. True means queued locally, never delivery.
bool send(const char* message);
// A buffer of maxText + 1 holds every message without truncation.
bool receive(char* out, std::size_t size);

}  // namespace adv::radio
