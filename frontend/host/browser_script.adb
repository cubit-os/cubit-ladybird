------------------------------------------------------------------------------
--  CuBit browser
--  Copyright (C) 2026 Jon Andrew
--  SPDX-License-Identifier: GPL-3.0-or-later
------------------------------------------------------------------------------
with Ada.Command_Line; use Ada.Command_Line;
with Ada.Directories;
with Ada.Streams.Stream_IO;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;
with Ada.Text_IO; use Ada.Text_IO;
with Interfaces; use Interfaces;
with Interfaces.C;
with System;
with CuBit.Appearance;
with CuBit.UI;
with CuBit.UI.Controls;
with CuBit.UI.Menus;
with CuBit.UI.State;
with CuBit.Keys;
with Browser_Core;
with Client_Text_Encoding;
with Browser_Host; use Browser_Host;
with Browser_View; use Browser_View;

--  The browser window, scripted and headless (Linux-hosted): the same view
--  and core as the interactive window, drawing into memory. It drives the
--  window as a person would, through its own input:
--    1. the first page opens with the window;
--    2. Ctrl+T, the second address typed into the location field, Enter;
--    3. Ctrl+L in that tab, the third address typed, Enter;
--  and for each page waits for it to load and settle, saves the window
--  (PPM), scrolls the page with the wheel, a notch at a time at random
--  phases of the frame grid, and saves it again. Then it opens the
--  context menu on the page, closes it with Escape, and switches tabs with
--  Ctrl+Tab. It prints each input's latency through the core's stamps.
--    browser_script --hub PATH --theme PATH --out DIR [--fps N] [--notches N]
--                   [--size WxH] [--timeout S] [--latency-log CSV] URL...
--  Exit status 0 when every check passed.
procedure Browser_Script is
   package Keys renames CuBit.Keys;
   use type CuBit.UI.Rect;

   DEFAULT_WIDTH : constant := 1280;
   DEFAULT_HEIGHT : constant := 860;
   DEFAULT_NOTCHES : constant := 20;
   DEFAULT_TIMEOUT_S : constant := 60;
   MICROSECONDS_PER_SECOND : constant := 1_000_000;
   MICROSECONDS_PER_MILLISECOND : constant := 1_000;
   --  A page has settled when it stopped loading and no frame came for
   --  this long, or once it has been loaded this long (pages that animate).
   QUIET_US : constant := 1_500_000;
   LOADED_US : constant := 3_000_000;
   FRAME_WAIT_US : constant := 2_000_000;
   POLL_US : constant := 20_000;
   --  Inputs land at random phases of a 60 Hz frame.
   PHASE_SPREAD_US : constant := 16_667;
   MENU_WAIT_US : constant := 3_000_000;

   Hub, Theme, Out_Dir, Log : Unbounded_String;
   Width : Positive := DEFAULT_WIDTH;
   Height : Positive := DEFAULT_HEIGHT;
   Notches : Natural := DEFAULT_NOTCHES;
   Timeout_Us : Unsigned_64 := DEFAULT_TIMEOUT_S * MICROSECONDS_PER_SECOND;
   Frames_Per_Second : Float := 60.0;
   URLs : array (1 .. 3) of Unbounded_String;
   URL_Count : Natural := 0;

   Failures : Natural := 0;
   Window : Surface;
   View : View_State;
   UI : constant UI_Access := new CuBit.UI.State.UI_State;
   Map : constant Map_Access := new CuBit.UI.Controls.Control_Map;
   Last_Copy_Us : Unsigned_64 := 0;
   Render_Count : Natural := 0;
   Render_Total_Us, Render_Max_Us : Unsigned_64 := 0;
   --  Frames drawn while a page loaded, and those whose Reload/Stop button
   --  (the nav bar's third) did not carry Stop's chord, Esc.
   Loading_Frames, Wrong_Stop_Frames : Natural := 0;
   Seed : Unsigned_64 := 16#9E37_79B9_7F4A_7C15#;

   function Random_Below (Limit : Unsigned_64) return Unsigned_64 is
   begin
      --  xorshift64: varied enough for input phases, and repeatable.
      Seed := Seed xor Shift_Left (Seed, 13);
      Seed := Seed xor Shift_Right (Seed, 7);
      Seed := Seed xor Shift_Left (Seed, 17);
      return Seed mod Limit;
   end Random_Below;

   procedure Check (Ok : Boolean; What : String) is
   begin
      if Ok then
         Put_Line ("ok   " & What);
      else
         Put_Line ("FAIL " & What);
         Failures := Failures + 1;
      end if;
   end Check;

   --  One frame of the window's loop: what the core said, a repaint of
   --  what changed, the present. True when the page's frame was copied.
   function Frame return Boolean is
      Damage : CuBit.UI.Rect;
      Content : constant CuBit.UI.Rect := Content_Area (View);
      Started : Unsigned_64;
   begin
      Pump (View);
      Take_Damage (View, Damage);
      if CuBit.UI.Is_Empty (Damage) then
         return False;
      end if;
      Started := Browser_Core.Now_Us;
      Render (View, Canvas (Window, Damage), Bounds (Window), UI.all, Map.all);
      declare
         Spent : constant Unsigned_64 := Browser_Core.Now_Us - Started;
      begin
         Render_Count := Render_Count + 1;
         Render_Total_Us := Render_Total_Us + Spent;
         Render_Max_Us := Unsigned_64'Max (Render_Max_Us, Spent);
      end;
      if Loading (View) then
         Loading_Frames := Loading_Frames + 1;
         declare
            use type CuBit.Keys.Chord;
         begin
            if CuBit.UI.Controls.Shortcut (Map.all, TOOL_FIRST + 2) /= CuBit.Keys."+" (CuBit.Keys.Escape) then
               Wrong_Stop_Frames := Wrong_Stop_Frames + 1;
            end if;
         end;
      end if;
      Presented (View, Browser_Core.Now_Us);
      if not CuBit.UI.Is_Empty (Damage) and then Damage.x < Content.x + Content.w and then Content.x < Damage.x + Damage.w
        and then Damage.y < Content.y + Content.h and then Content.y < Damage.y + Damage.h
      then
         Last_Copy_Us := Browser_Core.Now_Us;
         return True;
      end if;
      return False;
   end Frame;

   procedure Run_For (Duration_Us : Unsigned_64) is
      Until_Us : constant Unsigned_64 := Browser_Core.Now_Us + Duration_Us;
   begin
      while Browser_Core.Now_Us < Until_Us loop
         if not Frame then
            Wait_For_Wake (Unsigned_64'Min (POLL_US, Until_Us - Browser_Core.Now_Us + 1));
         end if;
      end loop;
   end Run_For;

   --  Every input gets the next serial, as a platform numbers them.
   Last_Serial : Unsigned_64 := 0;

   procedure Send (Item : Event) is
      Numbered : Event := Item;
   begin
      Last_Serial := Last_Serial + 1;
      Numbered.Serial := Last_Serial;
      if Item.Kind = Pointer_Event then
         Pointer (View, UI.all, Map.all, Numbered);
      else
         Handle (View, Numbered, Map.all);
      end if;
   end Send;

   procedure Press (Key : Keys.Key; Control : Boolean := False; Shift : Boolean := False; Alt : Boolean := False) is
   begin
      Send ((Kind => Key_Event, Key => Key, Control => Control, Shift => Shift, Alt => Alt,
             Stamp_Us => Browser_Core.Now_Us, others => <>));
      Send ((Kind => Key_Release, Key => Key, Control => Control, Shift => Shift, Alt => Alt, others => <>));
      declare
         Ignored : constant Boolean := Frame;
      begin
         null;
      end;
   end Press;

   function Question_Marks (Text : String) return Natural is
     ([for C of Text when C = '?' => 1]'Reduce ("+", 0));

   procedure Type_Text (Text : String) is
      Chunk : constant := MAXIMUM_EVENT_TEXT;
      First : Natural := Text'First;
   begin
      while First <= Text'Last loop
         declare
            Last : constant Natural := Natural'Min (Text'Last, First + Chunk - 1);
            E : Event := (Kind => Text_Event, Stamp_Us => Browser_Core.Now_Us, others => <>);
         begin
            E.Text (1 .. Last - First + 1) := Text (First .. Last);
            E.Text_Length := Last - First + 1;
            Send (E);
            First := Last + 1;
         end;
      end loop;
   end Type_Text;

   --  Wait for the page on display to load and settle.
   function Settle (Started : Unsigned_64; Frames_Before : Unsigned_32) return Boolean is
      Loaded_At : Unsigned_64 := 0;
      Saw_Loading : Boolean := False;
   begin
      loop
         if not Frame then
            Wait_For_Wake (POLL_US);
         end if;
         declare
            Now : constant Unsigned_64 := Browser_Core.Now_Us;
         begin
            Saw_Loading := Saw_Loading or else Loading (View);
            if Loading (View) then
               Loaded_At := 0;
            elsif Loaded_At = 0 then
               Loaded_At := Now;
            end if;
            if Frames (View) > Frames_Before and then Loaded_At /= 0
              and then (Saw_Loading or else Now - Started > QUIET_US)
              and then (Now - Last_Copy_Us > QUIET_US or else Now - Loaded_At > LOADED_US)
            then
               return True;
            elsif Now - Started > Timeout_Us or else Quit_Requested (View) then
               return False;
            end if;
         end;
      end loop;
   end Settle;

   function Name_For (URL : String) return String is
      First : Natural := URL'First;
      Last : Natural := URL'Last;
      Result : String := URL;
   begin
      for K in URL'First .. URL'Last - 2 loop
         if URL (K .. K + 2) = "://" then
            First := K + 3;
            exit;
         end if;
      end loop;
      for K in First .. URL'Last loop
         if URL (K) = '/' then
            Last := K - 1;
            exit;
         end if;
      end loop;
      for K in First .. Last loop
         Result (K) := (if URL (K) = '.' then '-' else URL (K));
      end loop;
      return Result (First .. Last);
   end Name_For;

   procedure Visit (K : Positive) is
      URL : constant String := To_String (URLs (K));
      Name : constant String := Name_For (URL);
      Started : constant Unsigned_64 := Browser_Core.Now_Us;
      Frames_Before : Unsigned_32 := 0;
      Tabs_Before : constant Natural := Tabs (View);
      Content : constant CuBit.UI.Rect := Content_Area (View);
   begin
      Put_Line ("== " & URL);
      if K = 2 then
         --  A new tab: Ctrl+T focuses its location field.
         Press (Keys.T, Control => True);
         Check (Tabs (View) = Tabs_Before + 1, "Ctrl+T opened a tab");
         Check (Location_Focused (View), "a new tab's location field has the focus");
      elsif K > 2 then
         Press (Keys.L, Control => True);
         Check (Location_Focused (View), "Ctrl+L focused the location field");
      end if;
      --  Frames of the tab on display (a new tab starts from none).
      Frames_Before := (if K = 1 then 0 else Frames (View));
      if K > 1 then
         Type_Text (URL);
         Press (Keys.Enter);
         Check (not Location_Focused (View), "Enter navigated and gave the page the focus");
      end if;
      declare
         Settled : constant Boolean := Settle (Started, Frames_Before);
         Load_Ms : constant Unsigned_64 := (Browser_Core.Now_Us - Started) / MICROSECONDS_PER_MILLISECOND;
         Title_Text : constant String := (if Active (View) = 0 then "" else Title (View, Active (View)));
      begin
         Put_Line ("PAGE " & URL & " title=""" & Title_Text & """ location=" & Location (View)
                   & " load_ms=" & Unsigned_64'Image (Load_Ms) & " frames=" & Unsigned_32'Image (Frames (View)));
         Check (Settled, Name & " loaded and settled");
         Check (Frames (View) > Frames_Before, Name & " presented frames");
         Check (Title_Text'Length > 0, Name & " has a title");
         --  The tab label is the title's UTF-8, and the faces draw every
         --  character of it (these sites' titles are Latin-1 and
         --  punctuation): no '?' stands in for one.
         Check (Active (View) /= 0
                and then Question_Marks (Client_Text_Encoding.Face_Text (Label (View, Active (View))))
                         = Question_Marks (Label (View, Active (View))),
                Name & "'s tab label is drawn whole: " & (if Active (View) = 0 then "" else Label (View, Active (View))));
      end;
      Save_PPM (Window, To_String (Out_Dir) & "/" & Name & "-top.ppm");
      declare
         Before : constant Unsigned_64 := Hash (Window, Content);
         Shown : Natural := 0;
      begin
         --  Scroll a notch at a time, each waited for, at random phases.
         for N in 1 .. Notches loop
            Run_For (Random_Below (PHASE_SPREAD_US) + 1);
            Send ((Kind => Wheel, Steps => -1, X => Content.x + Content.w / 2, Y => Content.y + Content.h / 2,
                   Stamp_Us => Browser_Core.Now_Us, others => <>));
            declare
               Sent : constant Unsigned_64 := Browser_Core.Now_Us;
            begin
               loop
                  if Frame then
                     Shown := Shown + 1;
                     exit;
                  end if;
                  exit when Browser_Core.Now_Us - Sent > FRAME_WAIT_US;
                  Wait_For_Wake (POLL_US);
               end loop;
            end;
         end loop;
         Run_For (QUIET_US / 2);
         Save_PPM (Window, To_String (Out_Dir) & "/" & Name & "-scrolled.ppm");
         Check (Notches = 0 or else Hash (Window, Content) /= Before, Name & " scrolled");
         Put_Line ("SCROLL " & Name & " notches=" & Natural'Image (Notches) & " shown=" & Natural'Image (Shown));
      end;
   end Visit;

   procedure Context_Menu is
      Content : constant CuBit.UI.Rect := Content_Area (View);
      X : constant Natural := Content.x + Content.w / 2;
      Y : constant Natural := Content.y + Content.h / 3;
      Started : constant Unsigned_64 := Browser_Core.Now_Us;
   begin
      Put_Line ("== context menu");
      Send ((Kind => Pointer_Event, Action => CuBit.UI.Controls.Pointer_Press, Button => Secondary, X => X, Y => Y,
             Stamp_Us => Browser_Core.Now_Us, others => <>));
      Send ((Kind => Pointer_Event, Action => CuBit.UI.Controls.Pointer_Release, Button => Secondary, X => X,
             Y => Y, others => <>));
      while not Menu_Open (View) and then Browser_Core.Now_Us - Started < MENU_WAIT_US loop
         if not Frame then
            Wait_For_Wake (POLL_US);
         end if;
      end loop;
      Run_For (QUIET_US / 4);
      Check (Menu_Open (View), "a secondary click on the page opened the context menu");
      Save_PPM (Window, To_String (Out_Dir) & "/context-menu.ppm");
      Press (Keys.Escape);
      Run_For (QUIET_US / 4);
      Check (not Menu_Open (View), "Escape closed the context menu");
   end Context_Menu;

   --  Typing into a page: a field whose text is the page's title, so what
   --  the page received can be read back. Keys reach it with their
   --  characters (key down and text fused), Backspace edits, and the
   --  clipboard chords go to the page: its paste reads the window's
   --  clipboard, its copy writes it.
   procedure Typing is
      PAGE : constant String :=
        "data:text/html,<title>-</title><input autofocus oninput=""document.title=this.value||'-'"">";
      Started : constant Unsigned_64 := Browser_Core.Now_Us;

      function Title_Now return String is (if Active (View) = 0 then "" else Title (View, Active (View)));

      procedure Wait_For_Title (Wanted : String) is
         Since : constant Unsigned_64 := Browser_Core.Now_Us;
      begin
         while Title_Now /= Wanted and then Browser_Core.Now_Us - Since < FRAME_WAIT_US loop
            if not Frame then
               Wait_For_Wake (POLL_US);
            end if;
         end loop;
      end Wait_For_Title;

      procedure Key_With_Text (C : Character) is
         Key : constant Keys.Key :=
           (if C = ' ' then Keys.Space else Keys.Key'Value ([C]));
         E : Event := (Kind => Text_Event, Stamp_Us => Browser_Core.Now_Us, others => <>);
      begin
         Send ((Kind => Key_Event, Key => Key, Stamp_Us => Browser_Core.Now_Us, others => <>));
         E.Text (1) := C;
         E.Text_Length := 1;
         Send (E);
         Send ((Kind => Key_Release, Key => Key, others => <>));
      end Key_With_Text;
   begin
      Put_Line ("== typing into a page");
      Press (Keys.T, Control => True);
      Type_Text (PAGE);
      Press (Keys.Enter);
      Wait_For_Title ("-");
      Check (Title_Now = "-", "the typing page loaded");
      Run_For (QUIET_US / 2);
      for C of String'("hello") loop
         Key_With_Text (C);
      end loop;
      Wait_For_Title ("hello");
      Check (Title_Now = "hello", "typed keys reached the page with their characters: " & Title_Now);
      Press (Keys.Backspace);
      Wait_For_Title ("hell");
      Check (Title_Now = "hell", "Backspace reached the page: " & Title_Now);
      Write_Clipboard ("XYZ");
      Press (Keys.V, Control => True);
      Wait_For_Title ("hellXYZ");
      Check (Title_Now = "hellXYZ", "Ctrl+V pasted the window's clipboard into the page: " & Title_Now);
      Write_Clipboard ("");
      Press (Keys.A, Control => True);
      Press (Keys.C, Control => True);
      declare
         Since : constant Unsigned_64 := Browser_Core.Now_Us;
      begin
         while Clipboard /= "hellXYZ" and then Browser_Core.Now_Us - Since < FRAME_WAIT_US loop
            if not Frame then
               Wait_For_Wake (POLL_US);
            end if;
         end loop;
      end;
      Check (Clipboard = "hellXYZ", "Ctrl+A, Ctrl+C copied the page's selection: " & Clipboard);
      Put_Line ("TYPING ms=" & Unsigned_64'Image ((Browser_Core.Now_Us - Started) / MICROSECONDS_PER_MILLISECOND));
      --  The window shows what the page has: its frames for the edits came.
      Run_For (QUIET_US / 2);
      Save_PPM (Window, To_String (Out_Dir) & "/typing.ppm");
   end Typing;

   --  A page's alert, confirm and prompt in the window's modal dialog
   --  (CuBit.UI.Message_Dialogs): each page puts the answer in its title.
   procedure Page_Dialogs is
      --  "Cafe -- naive" with e-acute, an em dash and i-diaeresis, in
      --  UTF-8 (U+00E9, U+2014, U+00EF).
      CAFE_TITLE : constant String :=
        "Caf" & Character'Val (16#C3#) & Character'Val (16#A9#) & " "
        & Character'Val (16#E2#) & Character'Val (16#80#) & Character'Val (16#94#) & " na"
        & Character'Val (16#C3#) & Character'Val (16#AF#) & "ve";
      function Title_Now return String is (if Active (View) = 0 then "" else Title (View, Active (View)));

      procedure Wait_Until (Done : access function return Boolean) is
         Since : constant Unsigned_64 := Browser_Core.Now_Us;
      begin
         while not Done.all and then Browser_Core.Now_Us - Since < Timeout_Us loop
            if not Frame then
               Wait_For_Wake (POLL_US);
            end if;
         end loop;
      end Wait_Until;

      function Open return Boolean is (Dialog_Open (View));

      procedure Visit_Page (Page : String) is
      begin
         Press (Keys.L, Control => True);
         Type_Text (Page);
         Press (Keys.Enter);
         Wait_Until (Open'Access);
         Run_For (QUIET_US / 4);
      end Visit_Page;

      Wanted : Unbounded_String;
      function Titled return Boolean is (Title_Now = To_String (Wanted));
   begin
      Put_Line ("== page dialogs");
      Visit_Page ("data:text/html,<script>document.title=confirm('Leave this page?')?'yes':'no'</script>");
      Check (Dialog_Open (View), "a page's confirm() opened the dialog");
      --  From its origin, not from whatever the page titles itself.
      Check (Dialog_Title (View) = "This page says", "a data: page's dialog is from ""This page"": "
             & Dialog_Title (View));
      Save_PPM (Window, To_String (Out_Dir) & "/dialog-confirm.ppm");
      Press (Keys.Enter);
      Wanted := To_Unbounded_String ("yes");
      Wait_Until (Titled'Access);
      Check (not Dialog_Open (View) and then Title_Now = "yes", "Enter accepted the confirm: " & Title_Now);

      Visit_Page ("data:text/html,<script>document.title=prompt('Name?'%2C'anon')</script>");
      Check (Dialog_Open (View), "a page's prompt() opened the dialog");
      Type_Text ("Ada");
      Save_PPM (Window, To_String (Out_Dir) & "/dialog-prompt.ppm");
      Press (Keys.Enter);
      Wanted := To_Unbounded_String ("Ada");
      Wait_Until (Titled'Access);
      Check (Title_Now = "Ada", "the prompt's typed answer reached the page: " & Title_Now);

      Visit_Page ("data:text/html,<script>document.title=confirm('Sure?')?'yes':'no'</script>");
      Press (Keys.Escape);
      Wanted := To_Unbounded_String ("no");
      Wait_Until (Titled'Access);
      Check (Title_Now = "no", "Escape cancelled the confirm: " & Title_Now);

      Visit_Page ("data:text/html,<script>alert('Hello%20from%20the%20page')%3Bdocument.title='after'</script>");
      Check (Dialog_Open (View), "a page's alert() opened the dialog");
      Press (Keys.Escape);
      Wanted := To_Unbounded_String ("after");
      Wait_Until (Titled'Access);
      Check (Title_Now = "after", "Escape acknowledged the alert and the page went on: " & Title_Now);

      --  UTF-8 in the window's own text: a title with Latin-1 letters and
      --  an em dash reaches the tab whole, and shows in the faces (the
      --  screenshot); its dialog's message too.
      Visit_Page ("data:text/html;charset=utf-8,<title>Caf%C3%A9%20%E2%80%94%20na%C3%AFve</title>"
                  & "<script>alert('D%C3%A9j%C3%A0%20vu%20%E2%80%9Cquoted%E2%80%9D%20%E2%82%AC5')</script>");
      Wanted := To_Unbounded_String (CAFE_TITLE);
      Wait_Until (Titled'Access);
      Check (Title_Now = CAFE_TITLE, "a UTF-8 title reached the tab whole: " & Title_Now);
      Check (Dialog_Open (View), "the UTF-8 alert opened");
      Save_PPM (Window, To_String (Out_Dir) & "/utf8-title.ppm");
      Press (Keys.Enter);
   end Page_Dialogs;

   --  The chrome's own controls: Alt+V opens the menu bar's View menu and
   --  Escape closes it; the tab strip's "+" opens a tab (Ctrl+W closes it).
   procedure Chrome_Controls is
      Before : constant Natural := Tabs (View);
      Plus : constant CuBit.UI.Rect := New_Tab_Area (View);
   begin
      Put_Line ("== chrome");
      Press (Keys.V, Alt => True);
      Check (Menu_Bar_Open (View), "Alt+V opened the View menu");
      declare
         --  The popup's own control (CuBit.UI.Menus registers it after the
         --  titles and items): drawn whole, every item, whatever the clip.
         Drawn : constant CuBit.UI.Rect :=
           CuBit.UI.Controls.Bounds (Map.all, MENU_BASE + CuBit.UI.Menus.Max_Menus + CuBit.UI.Menus.Max_Items);
      begin
         Check (not CuBit.UI.Is_Empty (Drawn) and then Drawn = Menu_Popup_Area (View),
                "the View menu is drawn whole (" & Natural'Image (Drawn.h) & " of"
                & Natural'Image (Menu_Popup_Area (View).h) & " pixels tall)");
      end;
      Save_PPM (Window, To_String (Out_Dir) & "/view-menu.ppm");
      Press (Keys.Escape);
      Check (not Menu_Bar_Open (View), "Escape closed the View menu");
      Send ((Kind => Pointer_Event, Action => CuBit.UI.Controls.Pointer_Press, Button => Primary,
             X => Plus.x + Plus.w / 2, Y => Plus.y + Plus.h / 2, Time_Ms => Browser_Core.Now_Us / 1_000, others => <>));
      Send ((Kind => Pointer_Event, Action => CuBit.UI.Controls.Pointer_Release, Button => Primary,
             X => Plus.x + Plus.w / 2, Y => Plus.y + Plus.h / 2, Time_Ms => Browser_Core.Now_Us / 1_000, others => <>));
      Run_For (QUIET_US);
      Check (Tabs (View) = Before + 1, "the tab strip's + opened a tab");
      Save_PPM (Window, To_String (Out_Dir) & "/new-tab.ppm");
      Press (Keys.W, Control => True);
      Run_For (QUIET_US);
   end Chrome_Controls;

   procedure Switch_Tabs is
      Before : constant Natural := Active (View);
   begin
      Put_Line ("== tabs");
      Press (Keys.Tab, Control => True);
      Run_For (QUIET_US);
      Check (Tabs (View) < 2 or else Active (View) /= Before, "Ctrl+Tab showed the next tab");
      Save_PPM (Window, To_String (Out_Dir) & "/tab-switch.ppm");
   end Switch_Tabs;

   --  The history and bookmark stores (LibWebView's, in the run's own data
   --  directory): Ctrl+D bookmarks the page and writes Bookmarks.json,
   --  Ctrl+D again removes it, visits are in the History database, and
   --  about:history and about:bookmarks open from their commands.
   function File_Text (Path : String) return String is
      package SIO renames Ada.Streams.Stream_IO;
      F : SIO.File_Type;
   begin
      if not Ada.Directories.Exists (Path) then
         return "";
      end if;
      SIO.Open (F, SIO.In_File, Path);
      declare
         Size : constant Natural := Natural (Ada.Directories.Size (Path));
         Text : String (1 .. Size);
      begin
         String'Read (SIO.Stream (F), Text);
         SIO.Close (F);
         return Text;
      end;
   end File_Text;

   function Contains (Text, Part : String) return Boolean is
     (Part'Length > 0 and then Part'Length <= Text'Length
      and then (for some I in Text'First .. Text'Last - Part'Length + 1 => Text (I .. I + Part'Length - 1) = Part));

   procedure Stores (Data : String) is
      Bookmarks_File : constant String := Data & "/Bookmarks.json";
      History_File : constant String := Data & "/History.db";
      function Is_Bookmarked return Boolean is (Bookmarked (View));
      function Not_Bookmarked return Boolean is (not Bookmarked (View));
      function Location_Is (Wanted : String) return Boolean is (Location (View) = Wanted);
      procedure Wait_Until (Done : access function return Boolean) is
         Since : constant Unsigned_64 := Browser_Core.Now_Us;
      begin
         while not Done.all and then Browser_Core.Now_Us - Since < Timeout_Us loop
            if not Frame then
               Wait_For_Wake (POLL_US);
            end if;
         end loop;
      end Wait_Until;
      Bookmarked_Tab : constant Natural := 1;
      --  The page's own entry in the file (the store starts with Ladybird's
      --  default bookmarks, some on the same sites).
      function Entry_Of (Page : String) return String is ("""url"":""" & Page & """");
   begin
      Put_Line ("== history and bookmarks");
      --  The first site's tab.
      for Step in 1 .. Tabs (View) loop
         exit when Active (View) = Bookmarked_Tab;
         Press (Keys.Page_Up, Control => True);
      end loop;
      Run_For (QUIET_US / 4);
      declare
         Page : constant String := Location (View);
      begin
         Press (Keys.D, Control => True);
         Wait_Until (Is_Bookmarked'Access);
         Check (Bookmarked (View), "Ctrl+D bookmarked " & Page);
         Run_For (QUIET_US / 4);
         Check (Contains (File_Text (Bookmarks_File), Entry_Of (Page)), "Bookmarks.json holds it");
         Press (Keys.D, Control => True);
         Wait_Until (Not_Bookmarked'Access);
         Run_For (QUIET_US / 4);
         Check (not Bookmarked (View) and then not Contains (File_Text (Bookmarks_File), Entry_Of (Page)),
                "Ctrl+D again removed it");
         Press (Keys.D, Control => True);
         Wait_Until (Is_Bookmarked'Access);
      end;
      Check (Ada.Directories.Exists (History_File) and then Natural (Ada.Directories.Size (History_File)) > 0,
             "the visits went to the History database");
      Press (Keys.H, Control => True);
      declare
         function History_Shown return Boolean is (Location_Is ("about:history"));
      begin
         Wait_Until (History_Shown'Access);
      end;
      Run_For (QUIET_US);
      Check (Location (View) = "about:history", "Ctrl+H opened about:history: " & Location (View));
      Save_PPM (Window, To_String (Out_Dir) & "/history.ppm");
      Press (Keys.O, Control => True, Shift => True);
      declare
         function Bookmarks_Shown return Boolean is (Location_Is ("about:bookmarks"));
      begin
         Wait_Until (Bookmarks_Shown'Access);
      end;
      Run_For (QUIET_US);
      Check (Location (View) = "about:bookmarks", "Ctrl+Shift+O opened about:bookmarks: " & Location (View));
      Save_PPM (Window, To_String (Out_Dir) & "/bookmarks.ppm");
   end Stores;

   --  A URL longer than a form field's 1,024 bytes reaches the page whole:
   --  the title is after 3,000 bytes of comment.
   procedure Long_Location is
      LONG_TITLE : constant String := "long-url";
      Page : constant String := "data:text/html,%3C!--" & [1 .. 3_000 => 'a'] & "--%3E%3Ctitle%3E" & LONG_TITLE
        & "%3C/title%3E";
      function Titled return Boolean is (Active (View) /= 0 and then Title (View, Active (View)) = LONG_TITLE);
      Since : constant Unsigned_64 := Browser_Core.Now_Us;
   begin
      Put_Line ("== a long address");
      Press (Keys.L, Control => True);
      Type_Text (Page);
      Check (Location_Text (View) = Page, "the location field holds all"
             & Natural'Image (Page'Length) & " bytes:" & Natural'Image (Location_Text (View)'Length));
      Press (Keys.Enter);
      while not Titled and then Browser_Core.Now_Us - Since < Timeout_Us loop
         if not Frame then
            Wait_For_Wake (POLL_US);
         end if;
      end loop;
      Check (Titled, "the page saw the whole address");
   end Long_Location;

   --  The window's input watermark: a key press handed to the page is held
   --  (Unsettled_Input names it) until the frame showing it is presented.
   procedure Input_Hold is
      Since : Unsigned_64;
      Pressed : Unsigned_64;
      function Settled return Boolean is
        (Browser_Core.Unsettled_Input = 0 or else Browser_Core.Unsettled_Input > Pressed);
   begin
      Put_Line ("== input watermark");
      Run_For (QUIET_US / 4);
      Check (Browser_Core.Unsettled_Input = 0, "nothing held while idle");
      --  The view sends a key down with its character, or at its release.
      Send ((Kind => Key_Event, Key => Keys.Space, Stamp_Us => Browser_Core.Now_Us, others => <>));
      Pressed := Last_Serial;
      Send ((Kind => Key_Release, Key => Keys.Space, others => <>));
      Check (Browser_Core.Unsettled_Input = Pressed, "a key the page has not shown is held:"
             & Unsigned_64'Image (Browser_Core.Unsettled_Input) & " for" & Unsigned_64'Image (Pressed));
      Since := Browser_Core.Now_Us;
      while not Settled and then Browser_Core.Now_Us - Since < Timeout_Us loop
         if not Frame then
            Wait_For_Wake (POLL_US);
         end if;
      end loop;
      Check (Settled, "shown (or settled unshown), it is held no more");
   end Input_Hold;

   --  HiDPI: on a density-2 output the page renders at twice the content
   --  area's logical size (device pixels, device pixel ratio 2), and the
   --  window copies it into its device pixels.
   procedure High_Density is
      Before : Unsigned_32;
      Since : Unsigned_64;
      Logical : constant CuBit.UI.Rect := Content_Area (View);
      SCALE : constant := 2;
      --  The core's count (the view's refreshes with the tab's state).
      function Core_Frames return Unsigned_32 is
         S : Browser_Core.Tab_State;
      begin
         return (if Interfaces.C."/=" (Browser_Core.State_Of (Active_Tab (View), S), 0) then S.Frames else 0);
      end Core_Frames;
      function Redrawn return Boolean is (Core_Frames > Before);
   begin
      Put_Line ("== high density");
      --  A page with something on it: the first site's.
      for Step in 1 .. Tabs (View) loop
         exit when Active (View) = 1;
         Press (Keys.Page_Up, Control => True);
      end loop;
      Run_For (QUIET_US);
      Before := Core_Frames;
      Since := Browser_Core.Now_Us;
      Window := New_Surface (Width, Height, Scale => SCALE);
      --  The platform's configure: the whole window again.
      Send ((Kind => Resize, X => Width, Y => Height, others => <>));
      while not Redrawn and then Browser_Core.Now_Us - Since < Timeout_Us loop
         if not Frame then
            Wait_For_Wake (POLL_US);
         end if;
      end loop;
      Run_For (QUIET_US);
      Check (Page_Width (View) = SCALE * Logical.w and then Page_Height (View) = SCALE * Logical.h,
             "the page is sized in device pixels:" & Natural'Image (Page_Width (View)) & " x"
             & Natural'Image (Page_Height (View)));
      Check (Redrawn, "the page drew again at device pixel ratio 2");
      Save_PPM (Window, To_String (Out_Dir) & "/hidpi.ppm");
   end High_Density;

   --  Dir, emptied of an earlier run's stores (made if missing).
   function Fresh_Store (Dir : String) return String is
   begin
      if Ada.Directories.Exists (Dir) then
         Ada.Directories.Delete_Tree (Dir);
      end if;
      Ada.Directories.Create_Path (Dir);
      return Dir;
   end Fresh_Store;

   procedure Report is
      R : Browser_Core.Latency_Report;
      function Image (V : Unsigned_64) return String is
         S : constant String := Unsigned_64'Image (V);
      begin
         return S (S'First + 1 .. S'Last);
      end Image;
   begin
      Browser_Core.Latency (R);
      for S in Browser_Core.Stage loop
         Put_Line ("LATENCY " & Browser_Core.Stage'Image (S) & " n=" & Image (R.Stages (S).Count)
                   & " p50=" & Image (R.Stages (S).P50_Us) & " p90=" & Image (R.Stages (S).P90_Us)
                   & " p99=" & Image (R.Stages (S).P99_Us) & " max=" & Image (R.Stages (S).Max_Us) & " us");
      end loop;
      Put_Line ("FRAMES presented=" & Image (R.Frames) & " inputs=" & Image (R.Inputs) & " unshown="
                & Image (R.Unshown) & " copied_pixels=" & Image (R.Damage_Pixels) & " full_frame_pixels="
                & Image (R.Full_Frame_Pixels));
      if Render_Count > 0 then
         Put_Line ("RENDER frames=" & Natural'Image (Render_Count) & " mean_us="
                   & Image (Render_Total_Us / Unsigned_64 (Render_Count)) & " max_us=" & Image (Render_Max_Us));
      end if;
      Check (R.Stages (Browser_Core.Input_To_Present).Count > 0, "inputs were followed to their presents");
   end Report;

   I : Positive := 1;
begin
   while I <= Argument_Count loop
      declare
         A : constant String := Argument (I);
         function Next return String is (if I < Argument_Count then Argument (I + 1) else "");
      begin
         if A = "--hub" then Hub := To_Unbounded_String (Next); I := I + 1;
         elsif A = "--theme" then Theme := To_Unbounded_String (Next); I := I + 1;
         elsif A = "--out" then Out_Dir := To_Unbounded_String (Next); I := I + 1;
         elsif A = "--latency-log" then Log := To_Unbounded_String (Next); I := I + 1;
         elsif A = "--fps" then Frames_Per_Second := Float'Value (Next); I := I + 1;
         elsif A = "--notches" then Notches := Natural'Value (Next); I := I + 1;
         elsif A = "--timeout" then Timeout_Us := Unsigned_64'Value (Next) * MICROSECONDS_PER_SECOND; I := I + 1;
         elsif A = "--size" then
            declare
               S : constant String := Next;
            begin
               for K in S'Range loop
                  if S (K) = 'x' then
                     Width := Positive'Value (S (S'First .. K - 1));
                     Height := Positive'Value (S (K + 1 .. S'Last));
                  end if;
               end loop;
               I := I + 1;
            end;
         elsif URL_Count < URLs'Length then
            URL_Count := URL_Count + 1;
            URLs (URL_Count) := To_Unbounded_String (A);
         end if;
      end;
      I := I + 1;
   end loop;
   if Length (Hub) = 0 or else URL_Count = 0 then
      Put_Line ("usage: browser_script --hub PATH --theme PATH --out DIR [--fps N] [--notches N] URL...");
      Set_Exit_Status (2);
      return;
   end if;
   CuBit.UI.Set_Color_Scheme (CuBit.Appearance.Alloy_Light);
   Window := New_Surface (Width, Height);
   declare
      Hub_Path : aliased constant String := To_String (Hub);
      Theme_Path : aliased constant String := To_String (Theme);
      Log_Path : aliased constant String := To_String (Log);
      --  A fresh store for the run: what it records is what it checks.
      Data_Path : aliased constant String := Fresh_Store (To_String (Out_Dir) & "/stores");
      Started : Boolean;
   begin
      Initialize
        (View,
         (Hub_Path => Hub_Path'Unchecked_Access,
          Theme_Path => (if Theme_Path'Length > 0 then Theme_Path'Unchecked_Access else null),
          Latency_Log => (if Log_Path'Length > 0 then Log_Path'Unchecked_Access else null),
          Data_Directory => Data_Path'Unchecked_Access,
          Dark => False,
          Frames_Per_Second => Frames_Per_Second,
          Wake => Browser_Host.Wake'Access,
          Wake_Context => System.Null_Address,
          Write_Clipboard => Browser_Host.Write_Clipboard'Access,
          Read_Clipboard => Browser_Host.Read_Clipboard'Access),
         To_String (URLs (1)), Width, Height, Started);
      Check (Started, "the Hub started");
      if not Started then
         Set_Exit_Status (1);
         return;
      end if;
      Check (Active_Tab (View) /= Browser_Core.NO_TAB, "the first tab opened");
      for K in 1 .. URL_Count loop
         Visit (K);
      end loop;
      Context_Menu;
      Typing;
      Page_Dialogs;
      Switch_Tabs;
      Chrome_Controls;
      Stores (Data_Path);
      Long_Location;
      Input_Hold;
      High_Density;
      Report;
   end;
   Check (Loading_Frames > 0 and then Wrong_Stop_Frames = 0,
          "while loading, the Reload button is Stop and carries Esc (" & Natural'Image (Loading_Frames)
          & " frames, " & Natural'Image (Wrong_Stop_Frames) & " wrong)");
   Put_Line ((if Failures = 0 then "PASS" else "FAIL") & ":" & Natural'Image (Failures) & " failure(s)");
   Set_Exit_Status (if Failures = 0 then Success else Failure);
   --  The core's thread and the Hub end with the process.
   Browser_Core.Stop;
end Browser_Script;
