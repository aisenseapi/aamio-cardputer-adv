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
// Shared by the two QR layouts. Only the rows above the app canvas need a buffer.
constexpr int qrBand=26, qrWidth=204;
uint16_t qrTop[qrBand*qrWidth];
bool wideHeader=false;

// Original bitmaps for the two fixed-width fonts. Each row uses the low
// 7 or 5 bits. Leave the last column of each 8x16 or 6x8 cell for spacing.
struct Letter {
    uint8_t tail;  // UTF-8 byte after C3
    uint8_t normal[14];
    uint8_t small[8];
};
constexpr Letter letters[] = {
    {0x86, {0,0,31,20,20,36,36,39,68,124,68,68,71,0}, {15,10,10,19,30,18,19,0}},  // Æ
    {0x98, {0,1,30,34,69,69,73,73,81,81,34,60,64,0}, {15,17,19,21,25,17,30,0}},    // Ø
    {0x85, {8,20,8,0,8,20,20,34,34,62,65,65,65,0}, {4,10,4,10,17,31,17,0}},        // Å
    {0xa6, {0,0,0,0,0,54,9,9,63,72,72,73,54,0}, {0,0,26,5,31,20,11,0}},            // æ
    {0xb8, {0,0,0,0,1,30,34,69,73,81,34,60,64,0}, {0,1,14,19,21,25,14,16}},         // ø
    {0xa5, {0,8,20,8,0,60,2,2,30,34,34,38,26,0}, {4,10,4,14,1,15,17,15}},           // å
};

// One display cell per code point. A missing glyph becomes one '?', even
// when it crosses a line boundary. Leave the next character untouched.
uint8_t nextCell(const unsigned char*& p)
{
    uint8_t ch = *p++;
    if (ch < 0x80) return ch < 32 ? ' ' : ch == 127 ? '?' : ch;
    if (ch == 0xc3) {
        for (unsigned i = 0; i < sizeof(letters) / sizeof(letters[0]); ++i) {
            if (*p == letters[i].tail) {
                ++p;
                return 0x80 + i;
            }
        }
    }
    int more = ch < 0xc2 || ch > 0xf4 ? 0 : ch < 0xe0 ? 1 : ch < 0xf0 ? 2 : 3;
    while (more-- && (*p & 0xc0) == 0x80) ++p;
    return '?';
}

void drawLetter(int x, int y, const Letter& letter, bool tiny, uint32_t color)
{
    auto& c = GetHAL().canvas;
    const auto* bits = tiny ? letter.small : letter.normal;
    const int width = tiny ? 5 : 7;
    if (!tiny) ++y;
    for (int line = 0; line < (tiny ? 8 : 14); ++line) {
        for (int i = 0; i < width; ++i) {
            if (bits[line] & (1 << (width - 1 - i)))
                c.fillRect(x+i,y+line,1,1,color);
        }
    }
}

void text(int x, int y, const char* value, uint32_t color, uint32_t bg, bool tiny, int max = 99)
{
    auto& c = GetHAL().canvas;
    if (tiny) c.setFont(&fonts::Font0);
    else c.setFont(FONT_BASIC);
    const int width = tiny ? 6 : 8;
    int cap = (202 - x) / width;
    if (cap > max) cap = max;
    if (cap <= 0) return;
    char copy[34] = {};
    uint8_t cells[33];
    int n = 0;
    auto p = reinterpret_cast<const unsigned char*>(value);
    while (*p && n < cap && n < 33) {
        if (*p == '\r') { ++p; continue; }
        cells[n] = nextCell(p);
        copy[n] = cells[n] < 0x80 ? cells[n] : ' ';
        ++n;
    }
    c.setTextColor(color, bg);
    c.drawString(copy, x, y);
    for (int i = 0; i < n; ++i)
        if (cells[i] >= 0x80)
            drawLetter(x + i*width, y, letters[cells[i]-0x80], tiny, color);
}
void clear(bool tallQr=false, uint32_t background=ink) {
    if (!tallQr) releaseQr();
    auto& c = GetHAL().canvas;
    c.setTextDatum(0);
    c.setTextSize(1);
    c.fillScreen(background);
}

void drawGrid(const uint8_t* grid, int side, int width, int scale, bool inverted) {
    auto& c=GetHAL().canvas;
    const int x0=(width-side*scale)/2, y0=(135-side*scale)/2;
    memset(qrTop,inverted?0:0xff,qrBand*width*sizeof(uint16_t));
    if (!inverted) c.fillRect(0,0,width,109,TFT_WHITE);
    for (int index=0;index<side*side;++index) {
        if (!grid[index]) continue;
        const int x=x0+(index%side)*scale, y=y0+(index/side)*scale;
        for (int row=0;row<scale;++row) {
            if (y+row<qrBand)
                memset(qrTop+(y+row)*width+x,inverted?0xff:0,scale*sizeof(uint16_t));
            else c.fillRect(x,y+row-qrBand,scale,1,inverted?TFT_WHITE:TFT_BLACK);
        }
    }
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
    auto p = reinterpret_cast<const unsigned char*>(tag);
    int left = 198;
    while (*p && left >= 30) { nextCell(p); left -= 6; }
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
        const unsigned char* begin = p;
        const unsigned char* next = nullptr;
        int i = 0, last = -1;
        while (*p && *p != '\n' && i < 24) {
            if (*p == '\r') { ++p; continue; }
            if (nextCell(p) == ' ') { last = i; next = p; }
            ++i;
        }
        while (*p == '\r') ++p;
        if (*p == '\n') ++p;
        else if (*p == ' ') ++p;
        else if (*p && last > 6) { i = last; p = next; }
        if (paint && n >= skip && n < skip + count)
            screen::text(7,23+(first+n-skip)*17,reinterpret_cast<const char*>(begin),light,ink,false,i);
        ++n;
    }
    return n;
}
void releaseQr() {
    auto& h=GetHAL();
    wideHeader=false;
    if (h.qrHeaderActive) {
        h.qrHeaderActive=false;
        h.pushCanvasSystemBar();
    }
}
bool zeroQr(const uint8_t* publicKey) {
    uint8_t grid[aamio::zeroSide*aamio::zeroSide];
    if (!aamio::makeZeroQr(publicKey,grid)) return false;
    // Leave the whole field outside the 125 x 125 code dark, including the
    // single module left above and below it. All instructions live off-screen.
    clear(true,TFT_BLACK);
    drawGrid(grid,aamio::zeroSide,qrWidth,5,true);
    auto& h=GetHAL();
    wideHeader=true;
    h.qrHeaderActive=true;
    h.display.pushImage(36,0,qrWidth,qrBand,qrTop);
    h.pushCanvas();
    return true;
}
void qr(const char* value, const char* title, const char* status, bool details) {
    uint8_t grid[33*33] = {};
    int side = 0;
    if (!aamio::makeQr(value,grid,&side)) {
        start("QR code");
        lines("Use 1 to 78 bytes. Your draft is intact.");
        finish("Enter  Back");
        return;
    }
    // Use all 135 rows. The launcher reserves 26 above its 204x109 canvas.
    // At version 4 this gives 3 pixels per module and the full quiet zone.
    if (wideHeader) releaseQr();  // Restore the part to the right of the regular QR.
    clear(true);
    auto& h=GetHAL();
    constexpr int width=123;
    drawGrid(grid,side,width,width/(side+8),false);
    constexpr int col=124;
    if (strlen(title)>9) small(col,5,title,mint);
    else label(col,3,title,mint);
    if (status) {
        const bool poke=!strcmp(title,"Poke me");
        small(col,24,poke?"Z Zero QR":"Direct inbox",poke?mint:muted);
        small(col,36,status,mint);
        small(col,48,details?(poke?"Public key":"No signed TTL"):"Scan to share");
        small(col,60,details?"T Auto":"T Custom",mint);
        small(col,74,"Anyone can");
        small(col,84,"scan this.");
    } else {
        small(col,29,"Anyone can");
        small(col,42,"scan this.");
    }
    if (!strcmp(title,"Verifyum") && strlen(value)==48 && !strncmp(value,"https://",8)) {
        char half[14]={};
        memcpy(half,value+8,13);
        small(col,62,half,mint);
        memcpy(half,value+21,13);
        small(col,74,half,mint);
    }
    small(col,98,"Enter  Back",mint);
    h.qrHeaderActive=true;
    h.display.pushImage(36,0,width,qrBand,qrTop);
    h.pushCanvas();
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
