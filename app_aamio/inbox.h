// SPDX-License-Identifier: MIT
#pragma once
#include <cstddef>
#include <cstdint>

namespace adv {
struct Result;

// Call network operations and signed Earshot helpers from the sole app
// worker. Read the contact/sender and close only while the worker is idle.
// No implicit send or pairing. Review the entire public key before sending.
namespace inbox {
constexpr size_t contactSize = 65;  // address, space, public key and NUL
constexpr size_t packetSize = 124;
void open(Result& out);
bool contact(char* out65);
bool valid(const char* contact);
void send(const char* contact, const char* text, Result& out);
void receive(Result& out);
bool sender(char* out65);  // reply contact from the most recent successful read
bool contactPacket(uint8_t* out124);
bool parsePacket(const uint8_t* data, size_t size, char* out65);
void close();  // forget the private identity when the app closes
}  // namespace inbox
}  // namespace adv
