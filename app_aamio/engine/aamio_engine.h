#pragma once

namespace aamio {

// Synchronous, local diagnostics. No radio, saved identity or file access.
// Status, when requested, points to a string literal on both success and error.
bool roundTrip(const char* text, const char** status = nullptr);
bool selfTest(const char** status = nullptr);
bool earshotTest(const char** status = nullptr);

}  // namespace aamio
