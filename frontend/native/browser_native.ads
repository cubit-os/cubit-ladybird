------------------------------------------------------------------------------
--  CuBit browser
--  Copyright (C) 2026 Jon Andrew
--  SPDX-License-Identifier: GPL-3.0-or-later
--
--  The browser window on CuBit, as a library: the program's main is C++
--  (main.cpp, with Ladybird's libraries and CuBit's libc), which runs the
--  library's elaboration (cubit_browser_uiinit) and then Run.
------------------------------------------------------------------------------
package Browser_Native is
   procedure Run with Export, Convention => C, External_Name => "cubit_browser_window_main";
end Browser_Native;
