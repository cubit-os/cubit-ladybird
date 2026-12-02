------------------------------------------------------------------------------
--  CuBit browser
--  Copyright (C) 2026 Jon Andrew
--  SPDX-License-Identifier: GPL-3.0-or-later
--
--  @summary
--  The browser window (WEB-006 phase c): Ladybird's pages in a CuBit.UI
--  window. Tabs, the location field, back, forward, reload and stop, a
--  loading strip, a context menu and a status line of shortcut hints, all
--  toolkit widgets; the page itself is the Compositor's frame, copied in
--  where it changed (Browser_Core).
--
--  @description
--  Platform-free, as Files_View is: the native main (CuBit.UI.App) and the
--  hosted harnesses (frontend/host) translate their input into Events,
--  call Pump between frames, Render into their canvas, present what
--  Take_Damage said, and then call Presented. Nothing here blocks except
--  opening a tab, which waits for the Hub to make the view.
--
--  Keys: the keymap's chords are the window's before the page's (Ctrl+T
--  opens a tab whatever the page does with it), except Page_First ones,
--  which run only when the page leaves the key alone. Everything else goes
--  to the page while it has the focus, or to the location field.
------------------------------------------------------------------------------
with Interfaces; use Interfaces;
with System;
with CuBit.UI;
with CuBit.UI.Controls;
with CuBit.Keys;
with CuBit.UI.State;
with Browser_Core;

package Browser_View is
   package Controls renames CuBit.UI.Controls;

   type Event_Kind is (Key_Event, Key_Release, Text_Event, Pointer_Event, Wheel, Resize);
   type Button_Kind is (Primary, Secondary, Middle);
   MAXIMUM_EVENT_TEXT : constant := 32;
   type Event is record
      Kind : Event_Kind := Key_Event;
      Key : CuBit.Keys.Key := CuBit.Keys.Unknown;
      Shift, Control, Alt : Boolean := False;
      Repeat : Boolean := False;
      --  Text_Event: UTF-8, Text (1 .. Text_Length).
      Text : String (1 .. MAXIMUM_EVENT_TEXT) := [others => ' '];
      Text_Length : Natural range 0 .. MAXIMUM_EVENT_TEXT := 0;
      Action : Controls.Pointer_Action := Controls.Pointer_Move;
      Button : Button_Kind := Primary;
      X, Y : Natural := 0;
      --  Wheel: positive scrolls toward the top.
      Steps : Integer := 0;
      --  Monotonic milliseconds, for double clicks.
      Time_Ms : Unsigned_64 := 0;
      --  When the input happened (Browser_Core.Now_Us's clock), for its
      --  input-to-present latency.
      Stamp_Us : Unsigned_64 := 0;
      --  The platform's serial for the input (0: none): the page's inputs
      --  hold the window's input watermark until shown
      --  (Browser_Core.Unsettled_Input).
      Serial : Unsigned_64 := 0;
   end record;

   --  The platform's clipboard: Write puts text on it, Read takes it (the
   --  page asks for it on a paste). Hosted: SDL's; on CuBit: Desktop's.
   type Clipboard_Writer is access procedure (Text : String);
   type Clipboard_Reader is access procedure (Text : out String; Last : out Natural);

   type Start_Settings is record
      Hub_Path, Theme_Path, Latency_Log : access constant String;
      --  Where history and bookmarks are kept (the window's own place);
      --  null keeps them in memory for the session.
      Data_Directory : access constant String;
      Dark : Boolean := False;
      --  The display's refresh rate: the Compositor's frame grid.
      Frames_Per_Second : Float := 60.0;
      Wake : Browser_Core.Wake_Function := null;
      Wake_Context : System.Address := System.Null_Address;
      Write_Clipboard : Clipboard_Writer := null;
      Read_Clipboard : Clipboard_Reader := null;
   end record;

   --  Tabs at once (each is a Hub view and, for its site, a renderer).
   MAXIMUM_TABS : constant := 32;
   subtype Tab_Count is Natural range 0 .. MAXIMUM_TABS;
   subtype Tab_Index is Tab_Count range 1 .. MAXIMUM_TABS;

   --  Control IDs (CuBit.UI.Controls), for the platform and tests.
   CONTENT_ID : constant Controls.Control_ID := 10;
   LOCATION_ID : constant Controls.Control_ID := 11;
   TAB_STRIP_ID : constant Controls.Control_ID := 12;
   NEW_TAB_ID : constant Controls.Control_ID := 13;
   TOOL_FIRST : constant Controls.Control_ID := 20;
   PAGE_TOOL_FIRST : constant Controls.Control_ID := 30;
   POPUP_BASE : constant Controls.Control_ID := 100;
   --  The menu bar (CuBit.UI.Menus): MENU_BASE .. MENU_BASE + 72.
   MENU_BASE : constant Controls.Control_ID := 120;

   type View_State is limited private;
   type View_Access is access View_State;

   --  Start the core (the Hub) and open a first tab showing Start_Text (an
   --  address or words to search for) in a Width x Height window. Started
   --  is False when the Hub could not start.
   procedure Initialize
     (State : in out View_State; Settings : Start_Settings; Start_Text : String; Width, Height : Positive;
      Started : out Boolean);

   procedure Handle (State : in out View_State; Item : Event; Map : in out Controls.Control_Map);
   --  Between frames: take what the core says (states, frames, requests).
   procedure Pump (State : in out View_State);
   procedure Render
     (State : in out View_State; C : CuBit.UI.Canvas; Bounds : CuBit.UI.Rect;
      UI : in out CuBit.UI.State.UI_State; Map : in out Controls.Control_Map);
   --  What changed since the last Take_Damage; empty when nothing did.
   procedure Take_Damage (State : in out View_State; Area : out CuBit.UI.Rect);
   procedure Note_Damage (State : in out View_State; Area : CuBit.UI.Rect);
   --  The platform presented the last Render at Now_Us.
   procedure Presented (State : in out View_State; Now_Us : Unsigned_64);
   --  When the view next needs Pump and Render without input (the loading
   --  strip, tooltips, the modifier reveal): monotonic microseconds,
   --  Unsigned_64'Last for never.
   function Next_Deadline_Us (State : View_State) return Unsigned_64;
   function Quit_Requested (State : View_State) return Boolean;

   --  For tests and the scripted run.
   function Tabs (State : View_State) return Tab_Count;
   function Active (State : View_State) return Tab_Count;
   function Active_Tab (State : View_State) return Browser_Core.Tab_ID;
   function Title (State : View_State; K : Tab_Index) return String;
   --  What tab K shows (its title in the UI faces' repertoire).
   function Label (State : View_State; K : Tab_Index) return String;
   function Location (State : View_State) return String;
   --  The window's title (UTF-8): the active page's title and the
   --  browser's name, "<title> — Ladybird", or "Ladybird" when the page has
   --  none. The taskbar button shows it too.
   APPLICATION_NAME : constant String := "Ladybird";
   function Window_Title (State : View_State) return String;
   --  What the location field holds while it has the focus.
   function Location_Text (State : View_State) return String;
   --  The last render copied the page's frame (until Presented).
   function Page_Copied (State : View_State) return Boolean;
   function Loading (State : View_State) return Boolean;
   function Frames (State : View_State) return Unsigned_32;
   function Location_Focused (State : View_State) return Boolean;
   --  The tab on display's page is bookmarked.
   function Bookmarked (State : View_State) return Boolean;
   --  The page's size in device pixels (the content area at the density).
   function Page_Width (State : View_State) return Natural;
   function Page_Height (State : View_State) return Natural;
   function Menu_Open (State : View_State) return Boolean;
   function Dialog_Open (State : View_State) return Boolean;
   --  Who the open dialog says it is from (its title).
   function Dialog_Title (State : View_State) return String;
   function Content_Area (State : View_State) return CuBit.UI.Rect;
   --  The tab strip's new-tab button, and whether a menu of the menu bar is open.
   function New_Tab_Area (State : View_State) return CuBit.UI.Rect;
   function Menu_Bar_Open (State : View_State) return Boolean;
   --  Where the open menu's popup belongs (laid out in the whole window).
   function Menu_Popup_Area (State : View_State) return CuBit.UI.Rect;
   function Hovered_Link (State : View_State) return String;
private
   TITLE_BYTES : constant := Browser_Core.TITLE_CAPACITY;
   URL_BYTES : constant := Browser_Core.URL_CAPACITY;

   type Tab_Entry is record
      Id : Browser_Core.Tab_ID := Browser_Core.NO_TAB;
      Title : String (1 .. TITLE_BYTES) := [others => ' '];
      Title_Length : Natural range 0 .. TITLE_BYTES := 0;
      URL : String (1 .. URL_BYTES) := [others => ' '];
      URL_Length : Natural range 0 .. URL_BYTES := 0;
      --  The page's address is longer than URL_BYTES (URL is its start).
      URL_Cut : Boolean := False;
      Hover : String (1 .. URL_BYTES) := [others => ' '];
      Hover_Length : Natural range 0 .. URL_BYTES := 0;
      Loading, Can_Go_Back, Can_Go_Forward, Crashed, Bookmarked : Boolean := False;
      Cursor : Browser_Core.Cursor_Kind := Browser_Core.Cursor_Default;
      Frames : Unsigned_32 := 0;
   end record;
   type Tab_Table is array (Tab_Index) of Tab_Entry;

   type View_Record;
   type View_Record_Access is access View_Record;
   type View_State is limited record
      Data : View_Record_Access;
   end record;
end Browser_View;
