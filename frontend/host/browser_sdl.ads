------------------------------------------------------------------------------
--  CuBit browser
--  Copyright (C) 2026 Jon Andrew
--  SPDX-License-Identifier: GPL-3.0-or-later
--
--  @summary
--  The hosted window's SDL2 glue (sdl/browser_sdl.c), as Ada sees it.
--  Linux-hosted only.
------------------------------------------------------------------------------
with Interfaces.C; use Interfaces.C;
with System;

package Browser_SDL is
   TEXT_BYTES : constant := 32;

   --  As struct browser_sdl_event in browser_sdl.c.
   type SDL_Kind is
     (None, Key_Down, Key_Up, Text, Button_Down, Button_Up, Motion, Wheel_Event, Resized, Quit, Woken)
   with Convention => C, Size => 32;
   for SDL_Kind use
     (None => 0, Key_Down => 1, Key_Up => 2, Text => 3, Button_Down => 4, Button_Up => 5, Motion => 6,
      Wheel_Event => 7, Resized => 8, Quit => 9, Woken => 10);
   type SDL_Event is record
      Kind : SDL_Kind;
      Scancode : int;
      Shift, Control, Alt : int;
      Repeat : int;
      X, Y : int;
      Wheel : int;
      Button : int;
      Time_Ms : unsigned;
      Text : char_array (1 .. TEXT_BYTES);
   end record with Convention => C;

   function SDL_Open (Width, Height : int) return int
     with Import, Convention => C, External_Name => "browser_sdl_open";
   function SDL_Surface (Pixels : out System.Address; Width, Height, Pitch : out int) return int
     with Import, Convention => C, External_Name => "browser_sdl_surface";
   procedure SDL_Present (X, Y, W, H : int) with Import, Convention => C, External_Name => "browser_sdl_present";
   function SDL_Next (Item : out SDL_Event; Timeout_Ms : int) return int
     with Import, Convention => C, External_Name => "browser_sdl_next";
   procedure SDL_Wake (Context : System.Address) with Import, Convention => C, External_Name => "browser_sdl_wake";
   procedure SDL_Set_Clipboard (Text : char_array; Bytes : int)
     with Import, Convention => C, External_Name => "browser_sdl_set_clipboard";
   function SDL_Get_Clipboard (Text : out char_array; Capacity : int) return int
     with Import, Convention => C, External_Name => "browser_sdl_get_clipboard";
   procedure SDL_Close with Import, Convention => C, External_Name => "browser_sdl_close";

end Browser_SDL;
