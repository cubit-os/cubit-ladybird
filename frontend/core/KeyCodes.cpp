/*
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <AK/Array.h>

#include "KeyCodes.h"

namespace CuBitBrowser {

using enum Web::UIEvents::KeyCode;

// Indexed by scancode, in the order of CuBit.UI.Keys.Key (set 1). The
// keypad's digits and dot share their scancodes with the navigation keys
// once the Desktop has taken the E0 prefix off, so they map to those.
static constexpr u32 SCANCODES = 0x80;
static constexpr u32 SCANCODE_F11 = 0x57;
static constexpr u32 SCANCODE_F12 = 0x58;
static constexpr u32 SCANCODE_SUPER = 0x5B;
static constexpr u32 SCANCODE_MENU = 0x5D;

static constexpr Array<KeyMapping, SCANCODES> make_table()
{
    Array<KeyMapping, SCANCODES> table {};
    Web::UIEvents::KeyCode const first_codes[] = {
        Key_Invalid,
        Key_Escape, Key_1, Key_2, Key_3, Key_4, Key_5, Key_6, Key_7, Key_8, Key_9, Key_0,
        Key_Minus, Key_Equal, Key_Backspace, Key_Tab,
        Key_Q, Key_W, Key_E, Key_R, Key_T, Key_Y, Key_U, Key_I, Key_O, Key_P, Key_LeftBracket, Key_RightBracket,
        Key_Return, Key_LeftControl,
        Key_A, Key_S, Key_D, Key_F, Key_G, Key_H, Key_J, Key_K, Key_L, Key_Semicolon, Key_Apostrophe, Key_Backtick,
        Key_LeftShift, Key_Backslash,
        Key_Z, Key_X, Key_C, Key_V, Key_B, Key_N, Key_M, Key_Comma, Key_Period, Key_Slash, Key_RightShift,
        Key_Asterisk, Key_LeftAlt, Key_Space, Key_CapsLock,
        Key_F1, Key_F2, Key_F3, Key_F4, Key_F5, Key_F6, Key_F7, Key_F8, Key_F9, Key_F10, Key_NumLock, Key_ScrollLock,
        Key_Home, Key_Up, Key_PageUp, Key_Minus, Key_Left, Key_5, Key_Right, Key_Plus, Key_End, Key_Down, Key_PageDown,
        Key_Insert, Key_Delete,
    };
    u32 scancode = 0;
    for (auto code : first_codes)
        table[scancode++].code = code;
    // The keypad's own: multiply, minus, 5 and plus.
    constexpr u32 keypad_multiply = 0x37, keypad_minus = 0x4A, keypad_5 = 0x4C, keypad_plus = 0x4E;
    for (auto keypad : { keypad_multiply, keypad_minus, keypad_5, keypad_plus })
        table[keypad].keypad = true;
    table[SCANCODE_F11].code = Key_F11;
    table[SCANCODE_F12].code = Key_F12;
    table[SCANCODE_SUPER].code = Key_LeftSuper;
    table[SCANCODE_MENU].code = Key_Menu;
    return table;
}

static constexpr auto s_table = make_table();

KeyMapping key_for_scancode(u32 scancode)
{
    if (scancode >= SCANCODES)
        return {};
    return s_table[scancode];
}

}
