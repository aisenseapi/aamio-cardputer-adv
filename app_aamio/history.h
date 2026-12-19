#pragma once
#include <cstddef>

namespace adv::history {
// These functions never mount, format or probe hardware. Use only on request.
// A confirmed save stores plaintext on the pre-mounted SD, keeping eight rows.
bool mounted();
bool save(const char* message);
unsigned count();
// Zero is newest. A small destination returns false without a partial message.
bool load(unsigned index, char* dst, size_t size);
}  // namespace adv::history
