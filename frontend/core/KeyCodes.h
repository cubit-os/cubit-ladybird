/*
 * Physical keys, as the CuBit desktop protocol sends them (set-1 scancodes,
 * the release bit and E0 prefix already taken off: CuBit.UI.Keys), to the
 * key codes of Ladybird's input events.
 *
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <AK/Types.h>
#include <LibWebCommon/UIEvents/KeyCode.h>

namespace CuBitBrowser {

struct KeyMapping {
    Web::UIEvents::KeyCode code { Web::UIEvents::KeyCode::Key_Invalid };
    bool keypad { false };
};

KeyMapping key_for_scancode(u32 scancode);

}
