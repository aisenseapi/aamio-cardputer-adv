#pragma once
// Runs the aamio-carry-v1 test vectors (docs/vectors.json, spec 8.3) through carry.cpp: keys, the PC's
// frames of exchanges A and C, a duplicate, and the device's own exchange B. Prints PASS/FAIL lines.
bool carrySelftest(void (*print)(const char*));
