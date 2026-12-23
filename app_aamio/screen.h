#pragma once
#include <cstdint>
namespace screen {
constexpr uint32_t ink = 0x0D1826, light = 0xF1F6FF, muted = 0x9AB2CB, mint = 0x5CE8C9;
void start(const char* title, const char* tag = "");
void finish(const char* hint);
void row(int line, const char* text, bool highlight = false);
void small(int x, int y, const char* text, uint32_t color = muted);
void label(int x, int y, const char* text, uint32_t color = light);
int lines(const char* text, int skip = 0, int count = 4, int first = 0, bool paint = true);
void releaseQr();
void qr(const char* text, const char* title, const char* status = nullptr, bool details = false);
bool zeroQr(const uint8_t* publicKey);
void saver(uint32_t tick, const char* topic, const char* tip);
}  // namespace screen
