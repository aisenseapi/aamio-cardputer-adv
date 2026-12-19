#include "screen.h"
#include "aamio_qr.h"
#include <apps/utils/common.h>
#include <apps/utils/theme.h>
#include <hal.h>
#include <cstring>
#include <cstdio>

namespace screen {
namespace {
constexpr uint32_t panel = 0x21364F;
void text(int x, int y, const char* value, uint32_t color, uint32_t bg, bool tiny, int max = 99)
{
    auto& c = GetHAL().canvas;
    if (tiny) c.setFont(&fonts::Font0);
    else c.setFont(FONT_BASIC);
    int cap = (202 - x) / (tiny ? 6 : 8);
    if (cap > max) cap = max;
    char copy[35] = {};
    int i = 0;
    for (auto p = reinterpret_cast<const unsigned char*>(value); *p && i < cap; ++p) {
        if ((*p & 0xc0) == 0x80) continue;
        copy[i++] = *p > 126 ? '?' : *p < 32 ? ' ' : *p;
    }
    c.setTextColor(color, bg);
    c.drawString(copy, x, y);
}
void clear() {
    auto& c = GetHAL().canvas;
    c.setTextDatum(0);
    c.setTextSize(1);
    c.fillScreen(ink);
}
}  // namespace

void small(int x, int y, const char* v, uint32_t color) { text(x,y,v,color,ink,true); }
void label(int x, int y, const char* v, uint32_t color) { text(x,y,v,color,ink,false); }
void start(const char* title, const char* tag) {
    clear();
    auto& c = GetHAL().canvas;
    c.drawLine(6,12,14,7,mint);
    c.fillCircle(6,12,3,mint);
    c.fillCircle(14,7,3,mint);
    int left = 198 - 6 * static_cast<int>(strlen(tag));
    text(22,2,title,light,ink,false,(left-24)/8);
    small(left,6,tag,mint);
    c.fillRect(5,20,194,1,panel);
}
void finish(const char* hint) {
    auto& h = GetHAL();
    h.canvas.fillRect(5,92,194,1,panel);
    small(6,97,hint,mint);
    h.pushCanvas();
}
void row(int i, const char* value, bool highlight) {
    const int y = 23 + i*17;
    if (highlight) GetHAL().canvas.fillRoundRect(3,y,198,17,4,mint);
    text(7,y,value,highlight ? ink : light,highlight ? mint : ink,false);
}
// Paginate at word boundaries. A long ID or URL uses the entire line.
int lines(const char* text, int skip, int count, int first, bool paint) {
    const unsigned char* p = reinterpret_cast<const unsigned char*>(text);
    int n = 0;
    while (*p) {
        char buf[25] = {};
        const unsigned char* next = nullptr;
        int i = 0, last = -1;
        while (*p && *p != '\n' && i < 24) {
            unsigned char ch = *p++;
            if ((ch & 0xc0) == 0x80 || ch == '\r') continue;
            if (ch == ' ') { last = i; next = p; }
            buf[i++] = ch > 126 ? '?' : ch < 32 ? ' ' : ch;
        }
        if (*p == '\n') ++p;
        else if (*p == ' ') ++p;
        else if (*p && last > 6) { buf[last] = 0; p = next; }
        if (paint && n >= skip && n < skip + count) row(first+n-skip,buf);
        ++n;
    }
    return n;
}
void qr(const char* value, const char* title) {
    uint8_t grid[33*33] = {};
    int side = 0;
    if (!aamio::makeQr(value,grid,&side)) {
        start("QR code");
        lines("Use 1 to 64 characters. Your draft is intact.");
        finish("Enter  Back");
        return;
    }
    clear();
    auto& c = GetHAL().canvas;
    const int scale = 101 / (side+8), base = 4 + (101-side*scale)/2;
    c.fillRect(4,4,101,101,TFT_WHITE);
    for (int i = 0; i < side*side; ++i)
        if (grid[i]) c.fillRect(base+(i%side)*scale,base+(i/side)*scale,scale,scale,TFT_BLACK);
    label(111,5,title,mint);
    label(111,29,"Anyone can");
    label(111,45,"scan this.");
    if (!strcmp(title,"Verifyum") && strlen(value)==48 && !strncmp(value,"https://",8)) {
        char half[14]={};
        memcpy(half,value+8,13);
        small(111,65,half,mint);
        memcpy(half,value+21,13);
        small(111,76,half,mint);
    }
    small(111,89,"Enter  Back",mint);
    GetHAL().pushCanvas();
}
void saver(uint32_t tick, const char* topic, const char* tip) {
    clear();
    auto& c = GetHAL().canvas;
    for (unsigned i = 1; i < 18; ++i) {
        int x = (i*73 + tick*(i%3+1)) % 204, y = (i*i*17) % 104 + 2;
        c.fillCircle(x,y,1,i%4 ? panel : 0x367977);
    }
    int t = (tick % 120);
    int x = 10 + (t<60 ? t : 120-t)/2;
    c.drawLine(x,23,x+14,14,mint);
    c.fillCircle(x,23,5,mint);
    c.fillCircle(x+14,14,5,mint);
    label(x+26,10,"aamio");
    label(9,40,topic,mint);
    small(9,65,tip,light);
    small(9,93,"Any key to return");
    GetHAL().pushCanvas();
}
}  // namespace screen
