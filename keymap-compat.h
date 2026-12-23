/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2019 Ha Thach (tinyusb.org)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#pragma once
#include <stdint.h>

// HID Keyboard/Keypad page 0x07. Only the usages consumed by Cardputer ADV.
enum KeScanCode_t {
    KEY_0 = 39,
    KEY_1 = 30,
    KEY_2 = 31,
    KEY_3 = 32,
    KEY_4 = 33,
    KEY_5 = 34,
    KEY_6 = 35,
    KEY_7 = 36,
    KEY_8 = 37,
    KEY_9 = 38,
    KEY_A = 4,
    KEY_APOSTROPHE = 52,
    KEY_B = 5,
    KEY_BACKSLASH = 49,
    KEY_BACKSPACE = 42,
    KEY_C = 6,
    KEY_CAPSLOCK = 57,
    KEY_COMMA = 54,
    KEY_D = 7,
    KEY_DOT = 55,
    KEY_E = 8,
    KEY_ENTER = 40,
    KEY_EQUAL = 46,
    KEY_F = 9,
    KEY_G = 10,
    KEY_GRAVE = 53,
    KEY_H = 11,
    KEY_I = 12,
    KEY_J = 13,
    KEY_K = 14,
    KEY_L = 15,
    KEY_LEFTALT = 226,
    KEY_LEFTBRACE = 47,
    KEY_LEFTCTRL = 224,
    KEY_LEFTMETA = 227,
    KEY_LEFTSHIFT = 225,
    KEY_M = 16,
    KEY_MINUS = 45,
    KEY_N = 17,
    KEY_NONE = 0,
    KEY_O = 18,
    KEY_P = 19,
    KEY_Q = 20,
    KEY_R = 21,
    KEY_RIGHTBRACE = 48,
    KEY_S = 22,
    KEY_SEMICOLON = 51,
    KEY_SLASH = 56,
    KEY_SPACE = 44,
    KEY_T = 23,
    KEY_TAB = 43,
    KEY_U = 24,
    KEY_V = 25,
    KEY_W = 26,
    KEY_X = 27,
    KEY_Y = 28,
    KEY_Z = 29,
};

// Modifier bits in the keyboard input report.
static constexpr unsigned KEY_MOD_LCTRL = 1u;
static constexpr unsigned KEY_MOD_LSHIFT = 2u;
static constexpr unsigned KEY_MOD_RSHIFT = 32u;
