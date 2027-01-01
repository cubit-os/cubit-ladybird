------------------------------------------------------------------------------
--  CuBit browser
--  Copyright (C) 2026 Jon Andrew
--  SPDX-License-Identifier: GPL-3.0-or-later
------------------------------------------------------------------------------
with Interfaces; use Interfaces;
with System;
with Interfaces.C;
with CuBit.Console_Route;
with CuBit.Desktop_Protocol;
with CuBit.Monotonic;
with CuBit.Service_Publications;
with Display_Timing_Publication;
with CuBit.Keys;
with CuBit.UI; use CuBit.UI;
with CuBit.UI.App;
with CuBit.UI.Clipboard;
with CuBit.UI.Controls;
with CuBit.UI.Input;
with CuBit.UI.State;
with Browser_Core;
with Browser_View; use Browser_View;

package body Browser_Native is

   --  The browser on CuBit (WEB-006 phase c2): the same view as the hosted
   --  window, in a Desktop window (CuBit.UI.App). Input comes from the window's
   --  surface ring; the page's frames are copied into the window's own frame
   --  buffer where they changed; the core's thread wakes this one through the
   --  process's wake word (CuBit.Wake_Words), so Run sleeps until there is
   --  input, a frame or a deadline, never polling. The clipboard is Desktop's
   --  (CuBit.UI.Clipboard), used only on the user's own gestures: a paste
   --  fetches the entry while the paste chord's ticket is fresh and answers
   --  the page's read with it; a page's copy runs within the copy chord's (or
   --  click's) window.
   use type CuBit.UI.Clipboard.Chord, CuBit.UI.Clipboard.Outcome;
   INITIAL_WIDTH : constant := 1280;
   INITIAL_HEIGHT : constant := 860;
   MINIMUM_WIDTH : constant := 480;
   MINIMUM_HEIGHT : constant := 320;
   MICROSECONDS_PER_MILLISECOND : constant := 1_000;
   CLIPBOARD_BYTES : constant := 65_536;
   --  The Hub's program, to the core's launch (HubLaunchCuBit.cpp:
   --  CuBitPort.launch_program, which this manifest's may_launch allows).
   --  The page theme is the core's platform default (install_root's
   --  share/Lagom/themes/Default.ini).
   HUB : aliased constant String := "ladybird-hub.app";

   --  A progress marker for the headless test (ladybird-browser-drive.py),
   --  on standard error, which reaches the log and the test's serial.
   procedure Say (Text : String) is
      Line : aliased constant String := Text & ASCII.NUL;
   begin
      Browser_Core.Note (Line'Address);
   end Say;

   --  The first tab's address (the parameter shim's longest field).
   START_URL_BYTES : constant := 1_024;
   Start_Address : String (1 .. START_URL_BYTES);
   Start_Length : Natural := 0;

   Win : CuBit.UI.App.Window;
   UI : CuBit.UI.State.UI_State;
   Controls : CuBit.UI.Controls.Control_Map;
   View : View_State;
   Started : Boolean := False;

   --  Set by the core's thread with the wake; taken by this one.
   Core_Pending : Boolean := True with Atomic;
   procedure Wake (Context : System.Address) with Convention => C;
   procedure Wake (Context : System.Address) is
      pragma Unreferenced (Context);
   begin
      Core_Pending := True;
      CuBit.UI.App.Wake_UI;
   end Wake;

   --  The paste chord's entry, fetched while its ticket is fresh, for the
   --  page's read that follows the chord.
   Pasted : String (1 .. CLIPBOARD_BYTES);
   Pasted_Last : Natural := 0;

   procedure Write_Clipboard (Text : String) is
      Result : CuBit.UI.Clipboard.Outcome;
   begin
      CuBit.UI.Clipboard.Copy_Text (CuBit.UI.App.Surface_ID (Win), Text, CuBit.UI.Clipboard.Ordinary, Result);
   end Write_Clipboard;

   procedure Read_Clipboard (Text : out String; Last : out Natural) is
      Count : constant Natural := Natural'Min (Pasted_Last, Text'Length);
   begin
      Text (Text'First .. Text'First + Count - 1) := Pasted (1 .. Count);
      Last := Text'First + Count - 1;
      Pasted_Last := 0;
   end Read_Clipboard;

   Last_Published : Unsigned_64 := 0;
   --  The page whose first presented frame was reported (headless
   --  tests wait for the line), its address's first bytes.
   ANNOUNCED_BYTES : constant := 120;
   Announced : String (1 .. ANNOUNCED_BYTES) := [others => ' '];
   Announced_Length : Natural := 0;
   --  The pointer buttons held at the last pointer event.
   Held_Buttons : Unsigned_64 := 0;

   procedure Pump_View (Dirty : in out Rect) is
      Area : Rect;
      Published : constant CuBit.UI.App.Publish_Record := CuBit.UI.App.Last_Publish;
   begin
      --  The last frame's publication closes its inputs' samples.
      if Published.Accepted and then Published.At_Us /= Last_Published then
         Last_Published := Published.At_Us;
         --  A frame of the page at Location itself, not of the page before
         --  it, which stays shown while the next one loads.
         if Page_Copied (View) and then Location (View)'Length > 0
           and then Interfaces.C."/=" (Browser_Core.Page_Frame_Current (Active_Tab (View)), 0)
         then
            declare
               Address : constant String := Location (View);
               Kept : constant Natural := Natural'Min (Address'Length, ANNOUNCED_BYTES);
            begin
               if Address (Address'First .. Address'First + Kept - 1) /= Announced (1 .. Announced_Length) then
                  Announced_Length := Kept;
                  Announced (1 .. Kept) := Address (Address'First .. Address'First + Kept - 1);
                  Say ("ladybird-browser: page frame presented " & Announced (1 .. Kept));
               end if;
            end;
         end if;
         Presented (View, Published.At_Us);
      end if;
      Core_Pending := False;
      Pump (View);
      Take_Damage (View, Area);
      if not Is_Empty (Area) then
         Dirty := (if Is_Empty (Dirty) then Area else Union_Rect (Dirty, Area));
      end if;
   end Pump_View;

   procedure Render (W : in out CuBit.UI.App.Window; Damage : Rect) is
   begin
      Browser_View.Render (View, CuBit.UI.App.Canvas (W, Damage), CuBit.UI.App.Full_Rect (W), UI, Controls);
   end Render;

   procedure Handle_Event
     (W : in out CuBit.UI.App.Window; Event : CuBit.UI.App.Input_Event; Dirty : in out Rect;
      Running : in out Boolean)
   is
      package Keys renames CuBit.Keys;
      Stamp : constant Unsigned_64 := Browser_Core.Now_Us;
      Held : constant Keys.Modifier_Set :=
        Keys.Modifiers_Of (if Event.kind in CuBit.UI.Input.INPUT_KEY_DOWN | CuBit.UI.Input.INPUT_KEY_UP
                           then CuBit.UI.Input.Key_Modifiers (Event)
                           else CuBit.UI.Input.Pointer_Modifiers (Event));
      Base : constant Browser_View.Event :=
        (Shift => Held (Keys.Shift), Control => Held (Keys.Ctrl), Alt => Held (Keys.Alt),
         Time_Ms => CuBit.Monotonic.Milliseconds, Stamp_Us => Stamp, Serial => Event.serial, others => <>);
      Next : Browser_View.Event := Base;
   begin
      case Event.kind is
         when CuBit.UI.Input.INPUT_CLOSE_REQUEST =>
            Running := False;
         when CuBit.UI.Input.INPUT_CONFIGURE =>
            Dirty := CuBit.UI.App.Full_Rect (W);
            Next.Kind := Resize;
            Next.X := CuBit.UI.App.Width (W);
            Next.Y := CuBit.UI.App.Height (W);
            Handle (View, Next, Controls);
         when CuBit.UI.Input.INPUT_KEY_DOWN | CuBit.UI.Input.INPUT_KEY_UP =>
            Next.Kind := (if Event.kind = CuBit.UI.Input.INPUT_KEY_DOWN then Key_Event else Key_Release);
            Next.Key := Keys.Key_Of (Event.payload0);
            Next.Repeat := CuBit.UI.Input.Is_Repeat (Event);
            --  A paste chord: take the entry now, while its ticket is fresh.
            if Event.kind = CuBit.UI.Input.INPUT_KEY_DOWN
              and then CuBit.UI.Clipboard.Chord_Of (Event.payload0, CuBit.UI.Input.Key_Modifiers (Event))
                         = CuBit.UI.Clipboard.Paste_Chord
            then
               declare
                  Kind : CuBit.UI.Clipboard.Sensitivity;
                  Result : CuBit.UI.Clipboard.Outcome;
               begin
                  CuBit.UI.Clipboard.Paste_Text
                    (CuBit.UI.App.Surface_ID (W), CuBit.UI.Clipboard.Ordinary, Pasted, Pasted_Last, Kind, Result);
                  if Result /= CuBit.UI.Clipboard.Done then
                     Pasted_Last := 0;
                  end if;
               end;
            end if;
            Handle (View, Next, Controls);
         when CuBit.UI.Input.INPUT_TEXT =>
            --  One code point per event, as UTF-8.
            declare
               Code : constant Unsigned_64 := Event.payload0 and 16#1F_FFFF#;
               function Byte (Value : Unsigned_64) return Character is (Character'Val (Natural (Value and 16#FF#)));
            begin
               Next.Kind := Text_Event;
               if Code < 16#80# then
                  Next.Text (1) := Byte (Code);
                  Next.Text_Length := 1;
               elsif Code < 16#800# then
                  Next.Text (1 .. 2) := [Byte (16#C0# or Shift_Right (Code, 6)), Byte (16#80# or (Code and 16#3F#))];
                  Next.Text_Length := 2;
               elsif Code < 16#1_0000# then
                  Next.Text (1 .. 3) := [Byte (16#E0# or Shift_Right (Code, 12)),
                                         Byte (16#80# or (Shift_Right (Code, 6) and 16#3F#)),
                                         Byte (16#80# or (Code and 16#3F#))];
                  Next.Text_Length := 3;
               else
                  Next.Text (1 .. 4) := [Byte (16#F0# or Shift_Right (Code, 18)),
                                         Byte (16#80# or (Shift_Right (Code, 12) and 16#3F#)),
                                         Byte (16#80# or (Shift_Right (Code, 6) and 16#3F#)),
                                         Byte (16#80# or (Code and 16#3F#))];
                  Next.Text_Length := 4;
               end if;
               Handle (View, Next, Controls);
            end;
         when CuBit.UI.Input.INPUT_POINTER_DOWN | CuBit.UI.Input.INPUT_POINTER_UP | CuBit.UI.Input.INPUT_POINTER_MOVE =>
            --  After Run's retained dispatch (capture, hover, the toolbar's
            --  buttons). The desktop reports the primary button's edges as
            --  presses; the others arrive as changes in the held buttons.
            Next.Kind := Pointer_Event;
            Next.X := CuBit.UI.Input.Pointer_X (Event);
            Next.Y := CuBit.UI.Input.Pointer_Y (Event);
            Next.Action := (if Event.kind = CuBit.UI.Input.INPUT_POINTER_DOWN then CuBit.UI.Controls.Pointer_Press
                            elsif Event.kind = CuBit.UI.Input.INPUT_POINTER_UP
                            then CuBit.UI.Controls.Pointer_Release
                            else CuBit.UI.Controls.Pointer_Move);
            declare
               PRIMARY_BIT : constant Unsigned_64 := 1;
               SECONDARY_BIT : constant Unsigned_64 := 2;
               MIDDLE_BIT : constant Unsigned_64 := 4;
               Buttons : constant Unsigned_64 := CuBit.UI.Input.Pointer_Buttons (Event);
            begin
               if Event.kind = CuBit.UI.Input.INPUT_POINTER_MOVE
                 and then (Held_Buttons and PRIMARY_BIT) /= 0
                 and then (Buttons and PRIMARY_BIT) = 0
               then
                  Next.Button := Primary;
                  Next.Action := CuBit.UI.Controls.Pointer_Release;
               elsif Event.kind = CuBit.UI.Input.INPUT_POINTER_MOVE
                 and then (Buttons and SECONDARY_BIT) /= (Held_Buttons and SECONDARY_BIT)
               then
                  Next.Button := Secondary;
                  Next.Action := (if (Buttons and SECONDARY_BIT) /= 0 then CuBit.UI.Controls.Pointer_Press
                                  else CuBit.UI.Controls.Pointer_Release);
               elsif Event.kind = CuBit.UI.Input.INPUT_POINTER_MOVE
                 and then (Buttons and MIDDLE_BIT) /= (Held_Buttons and MIDDLE_BIT)
               then
                  Next.Button := Middle;
                  Next.Action := (if (Buttons and MIDDLE_BIT) /= 0 then CuBit.UI.Controls.Pointer_Press
                                  else CuBit.UI.Controls.Pointer_Release);
               end if;
               Held_Buttons := Buttons and (PRIMARY_BIT or SECONDARY_BIT or MIDDLE_BIT);
            end;
            Handle (View, Next, Controls);
         when CuBit.UI.Input.INPUT_RESYNC =>
            Held_Buttons := CuBit.UI.Input.Pointer_Buttons (Event) and 7;
            Next.Kind := Pointer_Event;
            Next.X := CuBit.UI.Input.Pointer_X (Event);
            Next.Y := CuBit.UI.Input.Pointer_Y (Event);
            Next.Action := CuBit.UI.Controls.Pointer_Cancel;
            Handle (View, Next, Controls);
         when CuBit.UI.Input.INPUT_POINTER_WHEEL =>
            Next.Kind := Wheel;
            Next.Steps := CuBit.UI.Input.Pointer_Wheel_Delta (Event);
            Next.X := CuBit.UI.Input.Pointer_X (Event);
            Next.Y := CuBit.UI.Input.Pointer_Y (Event);
            Handle (View, Next, Controls);
         when others =>
            null;
      end case;
      Pump_View (Dirty);
      --  Before this event's frame: an input just handed to the page is
      --  held already (the core notes it as it is sent).
      CuBit.UI.App.Hold_Inputs_From (W, Browser_Core.Unsettled_Input);
      if Quit_Requested (View) then
         Running := False;
      end if;
   end Handle_Event;

   --  Run's deadline (a monotonic millisecond, 0 for none): now while the
   --  core has something waiting, else the view's own.
   function Deadline return Unsigned_64 is
      Due_Us : constant Unsigned_64 := Next_Deadline_Us (View);
      Now_Ms : constant Unsigned_64 := CuBit.Monotonic.Milliseconds;
      Published : constant CuBit.UI.App.Publish_Record := CuBit.UI.App.Last_Publish;
      Need_Announce : Boolean := False;
   begin
      if Published.Accepted and then Published.At_Us /= Last_Published
        and then Page_Copied (View) and then Location (View)'Length > 0
        and then Interfaces.C."/=" (Browser_Core.Page_Frame_Current (Active_Tab (View)), 0)
      then
         declare
            Address : constant String := Location (View);
            Kept : constant Natural := Natural'Min (Address'Length, ANNOUNCED_BYTES);
         begin
            Need_Announce :=
              Address (Address'First .. Address'First + Kept - 1) /= Announced (1 .. Announced_Length);
         end;
      end if;
      if Core_Pending or else Need_Announce then
         return Now_Ms;
      end if;
      return (if Due_Us = Unsigned_64'Last then 0 else Unsigned_64'Max (Due_Us / MICROSECONDS_PER_MILLISECOND, Now_Ms));
   end Deadline;

   --  The title Desktop has (the window's title bar and taskbar button).
   TITLE_BYTES : constant := 256;
   Shown_Title : String (1 .. TITLE_BYTES);
   Shown_Title_Length : Natural := 0;

   --  Text for a log line: printable ASCII as it is, other bytes as \xHH
   --  (the console carries ASCII only), so the test can check UTF-8 bytes.
   function Escaped (Text : String) return String is
      Hex : constant String := "0123456789ABCDEF";
      Result : String (1 .. Text'Length * 4);
      Used : Natural := 0;
   begin
      for C of Text loop
         if C in ' ' .. '~' then
            Used := Used + 1;
            Result (Used) := C;
         else
            Result (Used + 1 .. Used + 4) :=
              "\x" & Hex (Character'Pos (C) / 16 + 1) & Hex (Character'Pos (C) mod 16 + 1);
            Used := Used + 4;
         end if;
      end loop;
      return Result (1 .. Used);
   end Escaped;

   --  The window's title follows the active page's (Window_Title), set
   --  through the toolkit only when it changes; said once per change for
   --  the headless test.
   procedure Follow_Title (W : CuBit.UI.App.Window) is
      Wanted : constant String := Window_Title (View);
      Kept : constant Natural := Natural'Min (Wanted'Length, TITLE_BYTES);
   begin
      if Wanted (Wanted'First .. Wanted'First + Kept - 1) /= Shown_Title (1 .. Shown_Title_Length) then
         Shown_Title_Length := Kept;
         Shown_Title (1 .. Kept) := Wanted (Wanted'First .. Wanted'First + Kept - 1);
         CuBit.UI.App.Set_Title (W, Shown_Title (1 .. Kept));
         Say ("ladybird-browser: title " & Escaped (Shown_Title (1 .. Kept)));
      end if;
   end Follow_Title;

   procedure Tick (W : in out CuBit.UI.App.Window; Dirty : in out Rect; Running : in out Boolean) is
   begin
      Pump_View (Dirty);
      Follow_Title (W);
      --  The page's inputs not shown yet keep the frames' watermark short.
      CuBit.UI.App.Hold_Inputs_From (W, Browser_Core.Unsettled_Input);
      if Quit_Requested (View) then
         Running := False;
      end if;
   end Tick;

   procedure Run_Window is new CuBit.UI.App.Run
     (UI, Controls, Render => Render, Handle_Event => Handle_Event, Next_Deadline => Deadline,
      On_Deadline => Tick, Activity_Wait => True);

   Open_Outcome : CuBit.UI.App.Open_Result;

   --  Real display refresh rate from Desktop's display-timing publication
   --  (fallback 60 Hz if unavailable or not yet published).
   function Display_Frames_Per_Second return Float is
      use type System.Address;
      Addr : constant System.Address :=
        CuBit.Service_Publications.Address (CuBit.Service_Publications.Display_Timing);
      Sample : Display_Timing_Publication.Sample;
      Found  : Boolean := False;
   begin
      if Addr /= System.Null_Address then
         declare
            Page : Display_Timing_Publication.Page with Import, Address => Addr;
         begin
            Display_Timing_Publication.Read (Page, 0, Sample, Found);
         end;
         if Found and then Sample.Period_Us > 0 then
            declare
               Hz : constant Float := 1_000_000.0 / Float (Sample.Period_Us);
            begin
               return Float'Max (30.0, Float'Min (240.0, Hz));
            end;
         end if;
      end if;
      return 60.0;
   end Display_Frames_Per_Second;

   procedure Run is
   begin
      CuBit.Console_Route.Route_Named ("logstore");
      CuBit.UI.App.Trace_Wakes := True;
      CuBit.UI.App.Open
        (Win, INITIAL_WIDTH, INITIAL_HEIGHT,
         CuBit.Desktop_Protocol.Feature_Bits
           ([CuBit.Desktop_Protocol.Decorated | CuBit.Desktop_Protocol.Resizable |
             CuBit.Desktop_Protocol.Minimizable | CuBit.Desktop_Protocol.Maximizable |
             CuBit.Desktop_Protocol.Closeable | CuBit.Desktop_Protocol.Graceful_Close => True,
             others => False]),
         Open_Outcome, title => Browser_View.APPLICATION_NAME, protected_frames => True,
         minimum_width => MINIMUM_WIDTH, minimum_height => MINIMUM_HEIGHT);
      if Open_Outcome not in CuBit.UI.App.Opened then
         return;
      end if;
      Start_Length := Natural
        (Browser_Core.Start_URL (Start_Address'Address, Interfaces.C.size_t (START_URL_BYTES)));
      Initialize
        (View,
         --  Main lives as long as the program: its objects and subprograms
         --  outlive every use the view and the core make of them.
         --  History and bookmarks: data/ in the profile its parameters
         --  name (Browser_Core's platform default).
         (Hub_Path => HUB'Unchecked_Access, Theme_Path => null, Latency_Log => null,
          Data_Directory => null, Dark => False,
          Frames_Per_Second => Display_Frames_Per_Second,
          Wake => Wake'Unrestricted_Access, Wake_Context => System.Null_Address,
          Write_Clipboard => Write_Clipboard'Unrestricted_Access, Read_Clipboard => Read_Clipboard'Unrestricted_Access),
         --  The first tab: its parameters' start_url, checked by the core
         --  ("": about:blank).
         Start_Address (1 .. Start_Length),
         CuBit.UI.App.Width (Win), CuBit.UI.App.Height (Win), Started);
      if Started then
         Say ("ladybird-browser: window open");
         Run_Window (Win);
         Browser_Core.Stop;
      end if;
      CuBit.UI.App.Close (Win);
   end Run;

end Browser_Native;
