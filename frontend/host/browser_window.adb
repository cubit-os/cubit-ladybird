------------------------------------------------------------------------------
--  CuBit browser
--  Copyright (C) 2026 Jon Andrew
--  SPDX-License-Identifier: GPL-3.0-or-later
------------------------------------------------------------------------------
with Ada.Command_Line; use Ada.Command_Line;
with Ada.Environment_Variables;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;
with Ada.Text_IO;
with Interfaces; use Interfaces;
with Interfaces.C; use Interfaces.C;
with System;
with CuBit.Appearance;
with CuBit.UI;
with CuBit.UI.Controls;
with CuBit.UI.State;
with CuBit.Keys;
with Browser_Core;
with Browser_Host; use Browser_Host;
with Browser_View; use Browser_View;
with Browser_SDL; use Browser_SDL;

--  The browser in a Linux window (SDL2), for iterating on it: the same
--  view and core as on CuBit, real keyboard, text, pointer and wheel
--  input, partial presents of what changed. Linux-hosted only.
--    browser_window --hub PATH --theme PATH [--dark] [--fps N] [URL]
--  F12 shows the latency in the status line; Ctrl+Q quits.
procedure Browser_Window is
   package Keys renames CuBit.Keys;
   use type Keys.Key;

   INITIAL_WIDTH : constant := 1280;
   INITIAL_HEIGHT : constant := 860;
   IDLE_WAIT_MS : constant := 500;
   MICROSECONDS_PER_MILLISECOND : constant := 1_000;
   CLIPBOARD_BYTES : constant := 65_536;

   --  USB HID usages (SDL_Scancode) to the toolkit's physical keys.
   HID_A : constant := 4;
   HID_Z : constant := 29;
   HID_1 : constant := 30;
   HID_0 : constant := 39;
   HID_F1 : constant := 58;
   HID_F10 : constant := 67;
   LEFT_BUTTON : constant := 1;
   MIDDLE_BUTTON : constant := 2;
   RIGHT_BUTTON : constant := 3;
   type Letter_Table is array (HID_A .. HID_Z) of Keys.Key;
   LETTERS : constant Letter_Table :=
     [Keys.A, Keys.B, Keys.C, Keys.D, Keys.E, Keys.F, Keys.G, Keys.H, Keys.I, Keys.J, Keys.K, Keys.L, Keys.M,
      Keys.N, Keys.O, Keys.P, Keys.Q, Keys.R, Keys.S, Keys.T, Keys.U, Keys.V, Keys.W, Keys.X, Keys.Y, Keys.Z];

   function Key_Of (Code : int) return Keys.Key is
     (case Code is
         when HID_A .. HID_Z => LETTERS (Integer (Code)),
         when HID_1 .. HID_0 - 1 => Keys.Key'Val (Keys.Key'Pos (Keys.Digit_1) + Integer (Code) - HID_1),
         when HID_0 => Keys.Digit_0,
         when 40 => Keys.Enter, when 41 => Keys.Escape, when 42 => Keys.Backspace, when 43 => Keys.Tab,
         when 44 => Keys.Space, when 45 => Keys.Minus, when 46 => Keys.Equals, when 47 => Keys.Left_Bracket,
         when 48 => Keys.Right_Bracket, when 49 => Keys.Backslash, when 51 => Keys.Semicolon,
         when 52 => Keys.Apostrophe, when 53 => Keys.Grave, when 54 => Keys.Comma, when 55 => Keys.Period,
         when 56 => Keys.Slash, when 57 => Keys.Caps_Lock,
         when HID_F1 .. HID_F10 => Keys.Key'Val (Keys.Key'Pos (Keys.F1) + Integer (Code) - HID_F1),
         when 68 => Keys.F11, when 69 => Keys.F12,
         when 73 => Keys.Insert, when 74 => Keys.Home, when 75 => Keys.Page_Up, when 76 => Keys.Delete,
         when 77 => Keys.End_Key, when 78 => Keys.Page_Down, when 79 => Keys.Right, when 80 => Keys.Left,
         when 81 => Keys.Down, when 82 => Keys.Up, when 101 => Keys.Menu,
         when 224 | 228 => Keys.Control_Key, when 225 => Keys.Left_Shift_Key, when 229 => Keys.Right_Shift_Key,
         when 226 | 230 => Keys.Alt_Key,
         when others => Keys.Unknown);

   procedure Write_Clipboard (Text : String) is
   begin
      SDL_Set_Clipboard (To_C (Text, Append_Nul => False) & [nul], int (Text'Length));
   end Write_Clipboard;

   procedure Read_Clipboard (Text : out String; Last : out Natural) is
      Buffer : char_array (1 .. CLIPBOARD_BYTES);
      Count : constant Natural :=
        Natural'Min (Natural (SDL_Get_Clipboard (Buffer, int (CLIPBOARD_BYTES))), Text'Length);
   begin
      for K in 1 .. Count loop
         Text (Text'First + K - 1) := To_Ada (Buffer (size_t (K)));
      end loop;
      Last := Text'First + Count - 1;
   end Read_Clipboard;

   Hub, Theme, URL : Unbounded_String;
   Dark : Boolean := False;
   Frames_Per_Second : Float := 60.0;
   View : View_State;
   UI : constant UI_Access := new CuBit.UI.State.UI_State;
   Map : constant Map_Access := new CuBit.UI.Controls.Control_Map;
   Item : SDL_Event;
   Running : Boolean := True;
   Damage : CuBit.UI.Rect;
   Pixels_At : System.Address;
   Width, Height, Pitch : int;
   Forced_Full : Boolean := True;
   Started : Boolean;

   function Wait_Ms return int is
      Due : constant Unsigned_64 := Next_Deadline_Us (View);
      Now : constant Unsigned_64 := Browser_Core.Now_Us;
   begin
      return (if Due = Unsigned_64'Last then IDLE_WAIT_MS
              elsif Due <= Now then 1
              else int (Unsigned_64'Min ((Due - Now) / MICROSECONDS_PER_MILLISECOND + 1, IDLE_WAIT_MS)));
   end Wait_Ms;

   procedure Translate (E : SDL_Event) is
      Stamp : constant Unsigned_64 := Browser_Core.Now_Us;
      Base : constant Event :=
        (Shift => E.Shift /= 0, Control => E.Control /= 0, Alt => E.Alt /= 0, X => Natural (int'Max (E.X, 0)),
         Y => Natural (int'Max (E.Y, 0)), Time_Ms => Unsigned_64 (E.Time_Ms), Stamp_Us => Stamp, others => <>);
      Next : Event := Base;
   begin
      case E.Kind is
         when Key_Down | Key_Up =>
            Next.Kind := (if E.Kind = Key_Down then Key_Event else Key_Release);
            Next.Key := Key_Of (E.Scancode);
            Next.Repeat := E.Repeat /= 0;
            if Next.Key /= Keys.Unknown then
               Handle (View, Next, Map.all);
            end if;
         when Text =>
            declare
               S : constant String := To_Ada (E.Text);
            begin
               Next.Kind := Text_Event;
               Next.Text_Length := Natural'Min (S'Length, MAXIMUM_EVENT_TEXT);
               Next.Text (1 .. Next.Text_Length) := S (S'First .. S'First + Next.Text_Length - 1);
               Handle (View, Next, Map.all);
            end;
         when Button_Down | Button_Up =>
            Next.Kind := Pointer_Event;
            Next.Action := (if E.Kind = Button_Down then CuBit.UI.Controls.Pointer_Press
                            else CuBit.UI.Controls.Pointer_Release);
            Next.Button := (case E.Button is
                              when RIGHT_BUTTON => Secondary,
                              when MIDDLE_BUTTON => Middle,
                              when others => Primary);
            if E.Button in LEFT_BUTTON | MIDDLE_BUTTON | RIGHT_BUTTON then
               Pointer (View, UI.all, Map.all, Next);
            end if;
         when Motion =>
            Next.Kind := Pointer_Event;
            Next.Action := CuBit.UI.Controls.Pointer_Move;
            Pointer (View, UI.all, Map.all, Next);
         when Wheel_Event =>
            Next.Kind := Wheel;
            Next.Steps := Integer (E.Wheel);
            Handle (View, Next, Map.all);
         when Resized =>
            Forced_Full := True;
            Next.Kind := Resize;
            Handle (View, Next, Map.all);
         when Quit =>
            Running := False;
         when Woken | None =>
            null;
      end case;
   end Translate;

   --  Where history and bookmarks live: --data DIR, else the XDG data
   --  directory's cubit-browser (Linux-hosted only; CuBit's window keeps
   --  them in its own place).
   Data : Unbounded_String;
   function Data_Directory return String is
     (if Length (Data) > 0 then To_String (Data)
      elsif Ada.Environment_Variables.Exists ("XDG_DATA_HOME")
      then Ada.Environment_Variables.Value ("XDG_DATA_HOME") & "/cubit-browser"
      elsif Ada.Environment_Variables.Exists ("HOME")
      then Ada.Environment_Variables.Value ("HOME") & "/.local/share/cubit-browser"
      else "");

   I : Positive := 1;
begin
   while I <= Argument_Count loop
      declare
         A : constant String := Argument (I);
         function Value return String is (if I < Argument_Count then Argument (I + 1) else "");
      begin
         if A = "--hub" then Hub := To_Unbounded_String (Value); I := I + 1;
         elsif A = "--theme" then Theme := To_Unbounded_String (Value); I := I + 1;
         elsif A = "--fps" then Frames_Per_Second := Float'Value (Value); I := I + 1;
         elsif A = "--data" then Data := To_Unbounded_String (Value); I := I + 1;
         elsif A = "--dark" then Dark := True;
         else URL := To_Unbounded_String (A);
         end if;
      end;
      I := I + 1;
   end loop;
   CuBit.UI.Set_Color_Scheme
     (if Dark then CuBit.Appearance.Alloy_Dark else CuBit.Appearance.Alloy_Light);
   if SDL_Open (INITIAL_WIDTH, INITIAL_HEIGHT) = 0 then
      Ada.Text_IO.Put_Line ("browser-window: no SDL window (is DISPLAY or WAYLAND_DISPLAY set?)");
      return;
   end if;
   declare
      Hub_Path : aliased constant String := To_String (Hub);
      Theme_Path : aliased constant String := To_String (Theme);
      Data_Path : aliased constant String := Data_Directory;
      --  An empty directory keeps them in memory.
   begin
      Initialize
        (View,
         (Hub_Path => Hub_Path'Unchecked_Access,
          Theme_Path => (if Theme_Path'Length > 0 then Theme_Path'Unchecked_Access else null),
          Latency_Log => null,
          Data_Directory => (if Data_Path'Length > 0 then Data_Path'Unchecked_Access else null),
          Dark => Dark,
          Frames_Per_Second => Frames_Per_Second,
          Wake => SDL_Wake'Access,
          Wake_Context => System.Null_Address,
          Write_Clipboard => Write_Clipboard'Unrestricted_Access,
          Read_Clipboard => Read_Clipboard'Unrestricted_Access),
         To_String (URL), INITIAL_WIDTH, INITIAL_HEIGHT, Started);
      if not Started then
         Ada.Text_IO.Put_Line ("browser-window: the Hub did not start");
         SDL_Close;
         return;
      end if;
      while Running and then not Quit_Requested (View) loop
         if SDL_Next (Item, Wait_Ms) /= 0 then
            Translate (Item);
            while SDL_Next (Item, 0) /= 0 loop
               Translate (Item);
            end loop;
         end if;
         Pump (View);
         Take_Damage (View, Damage);
         if SDL_Surface (Pixels_At, Width, Height, Pitch) /= 0 then
            declare
               Full : constant CuBit.UI.Rect := (0, 0, Natural (Width), Natural (Height));
               Area : constant CuBit.UI.Rect := (if Forced_Full then Full else Damage);
               Target : constant CuBit.UI.Canvas :=
                 (addr => Pixels_At, width => Natural (Width), height => Natural (Height),
                  pitch => Natural (Pitch), clipEnabled => True, clip => Area, others => <>);
            begin
               if not CuBit.UI.Is_Empty (Area) then
                  Render (View, Target, Full, UI.all, Map.all);
                  SDL_Present (int (Area.x), int (Area.y), int (Area.w), int (Area.h));
                  Presented (View, Browser_Core.Now_Us);
                  Forced_Full := False;
               end if;
            end;
         end if;
      end loop;
   end;
   Browser_Core.Stop;
   SDL_Close;
end Browser_Window;
