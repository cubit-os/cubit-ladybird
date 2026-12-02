/*
 * The browser window's program on CuBit (WEB-006 phase c2). Its main is
 * C++ so that CuBit's libc starts the process as it starts Ladybird's
 * other programs (their launch transport, channels, threads); the window
 * itself is Ada (Browser_Native, a standalone library whose elaboration
 * runs here, explicitly).
 *
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

extern "C" void cubit_browser_uiinit(void);
extern "C" void cubit_browser_uifinal(void);
extern "C" void cubit_browser_window_main(void);

int main()
{
    cubit_browser_uiinit();
    cubit_browser_window_main();
    cubit_browser_uifinal();
    return 0;
}
