// SPDX-License-Identifier: MIT
#pragma once
#include <cstddef>
#include <cstdint>
namespace adv::device {
// The application is the sole owner. Never call during a network job.
constexpr unsigned maximum = 8;
enum class Storage { Empty, Locked, Error };
Storage storage(bool* pin = nullptr, bool* off = nullptr);
bool openOff(bool create);
bool disable(const char* currentPassword);
bool enable(const char* nextPassword);
bool change(const char* currentPassword, const char* nextPassword);
bool damaged();
bool replace(const char* newPin, bool damagedOnly=false);  // destructive replacement after confirmation only
bool unlock(const char* pass, bool create);
void lock();
bool unlocked();
const unsigned char* seed();
const char* key();
bool publicBytes(uint8_t (&out)[32]);
const char* tag();
bool link(char* out79);
bool known(const char* pub);
unsigned count();
bool contact(unsigned index, char* out44);
bool add(const char* pub);
bool remove(const char* pub);
}
