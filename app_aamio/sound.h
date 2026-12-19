// SPDX-License-Identifier: MIT
#pragma once

namespace adv {
struct Result;
// Run on the cancellable worker after the user approves one play or listen.
// Mode 0 = Audible, 1 = High, 2 = Ultra. Messages are public ASCII text.
void sound(bool listen, const char* text, unsigned mode, Result& out);
// Send one signed CZ01 inbox card or listen for one. A received card
// returns its public address and full key for review without pairing.
void soundContact(bool listen, unsigned mode, Result& out);
}  // namespace adv
