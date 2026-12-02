------------------------------------------------------------------------------
--  CuBit browser
--  Copyright (C) 2026 Jon Andrew
--  SPDX-License-Identifier: GPL-3.0-or-later
--
--  @summary
--  What the hosted (Linux) browser window and its scripted run share: an
--  in-memory window, PPM screenshots, the core's wake as an event to wait
--  for, a clipboard stand-in (Desktop's clipboard service on CuBit) and the
--  toolkit's retained pointer dispatch, as CuBit.UI.App.Run does natively.
--  Linux-hosted only: nothing here is CuBit integration.
------------------------------------------------------------------------------
with Interfaces; use Interfaces;
with System;
with CuBit.UI;
with CuBit.UI.Controls;
with CuBit.UI.State;
with Browser_View;

package Browser_Host is
   type Pixels is array (Natural range <>) of Unsigned_32;
   type Pixels_Access is access Pixels;
   --  Width x Height device pixels at Scale device pixels per logical one
   --  (a HiDPI output: 2).
   type Surface is record
      Width, Height : Natural := 0;
      Scale : Positive := 1;
      Image : Pixels_Access;
   end record;
   BYTES_PER_PIXEL : constant := 4;

   --  Width x Height logical pixels.
   function New_Surface (Width, Height : Positive; Scale : Positive := 1) return Surface;
   function Canvas (S : Surface; Damage : CuBit.UI.Rect) return CuBit.UI.Canvas;
   function Bounds (S : Surface) return CuBit.UI.Rect is (0, 0, S.Width / S.Scale, S.Height / S.Scale);
   procedure Save_PPM (S : Surface; Path : String);
   --  FNV-1a over the pixels of Area: did they change?
   function Hash (S : Surface; Area : CuBit.UI.Rect) return Unsigned_64;

   --  The core's wake (it calls Wake from its own thread): Wait_For_Wake
   --  returns when it came, or after Timeout_Us.
   procedure Wake (Context : System.Address) with Convention => C;
   procedure Wait_For_Wake (Timeout_Us : Unsigned_64);

   --  The clipboard stand-in: one text, in this process.
   procedure Write_Clipboard (Text : String);
   procedure Read_Clipboard (Text : out String; Last : out Natural);
   function Clipboard return String;

   type UI_Access is access CuBit.UI.State.UI_State;
   type Map_Access is access CuBit.UI.Controls.Control_Map;

   --  A pointer event through the retained dispatch (capture, hover, the
   --  toolbar's buttons), then to the view.
   procedure Pointer
     (View : in out Browser_View.View_State; UI : in out CuBit.UI.State.UI_State;
      Map : in out CuBit.UI.Controls.Control_Map; Item : Browser_View.Event);
end Browser_Host;
