------------------------------------------------------------------------------
--  CuBit browser
--  Copyright (C) 2026 Jon Andrew
--  SPDX-License-Identifier: GPL-3.0-or-later
------------------------------------------------------------------------------
with Interfaces.C; use Interfaces.C;
with System.Storage_Elements; use System.Storage_Elements;
with CuBit.UI.Button_Bars;
with CuBit.UI.Busy_Bars;
with CuBit.UI.Line_Edits;
with CuBit.UI.Menus;
with CuBit.UI.Icons;
with CuBit.UI.Message_Dialogs;
with CuBit.UI.Modifier_Reveal;
with CuBit.UI.Popup_Menus;
with CuBit.UI.Status_Lines;
with CuBit.UI.Tab_Strips;
with CuBit.UI.Tooltips;
with CuBit.UI.Widgets;
with CuBit.UI_Metrics;
with Browser_Commands;
with Client_Canvas_Geometry;
with Client_Text_Encoding;

package body Browser_View is
   use CuBit.UI;
   package Keys renames CuBit.Keys;
   --  The location field: long enough for long URLs (a pasted search, a
   --  data: address), unlike a form field (CuBit.UI.Editor's 1,024 bytes).
   LOCATION_CAPACITY : constant := 8_192;
   package Ed is new CuBit.UI.Line_Edits (LOCATION_CAPACITY);
   package Geometry renames Client_Canvas_Geometry;
   package BC renames Browser_Core;
   package Cmd renames Browser_Commands;
   package Menus renames CuBit.UI.Popup_Menus;
   package Bar_Menus renames CuBit.UI.Menus;
   package Strips renames CuBit.UI.Tab_Strips;
   package Dialogs renames CuBit.UI.Message_Dialogs;
   package Tooltips renames CuBit.UI.Tooltips;
   package Reveal renames CuBit.UI.Modifier_Reveal;
   package Bars is new CuBit.UI.Button_Bars
     (Cmd.Map, Cmd.Caption, Cmd.Description, Cmd.Enabled, Cmd.Checked, Cmd.Shade, Cmd.Picture);
   use type Keys.Key, Keys.Chord;
   use type BC.Notice_Kind;
   use type CuBit.UI.Icons.Icon, Cmd.Command, Cmd.Menu_Name;
   use type Controls.Pointer_Action;

   ---------------------------------------------------------------------------
   --  Geometry (logical pixels, from the em).
   ---------------------------------------------------------------------------
   M_S : constant := CuBit.UI_Metrics.Space_S;
   MENU_BAR_HEIGHT : constant := CuBit.UI_Metrics.Menu_Bar_Height;
   MENU_ROW_HEIGHT : constant := CuBit.UI_Metrics.Row_Height;
   TAB_ROW_HEIGHT : constant := Strips.ROW_HEIGHT;
   TOOL_ROW_HEIGHT : constant := Bars.ICON_BUTTON_SIZE + 2 * M_S;
   NAV_BAR_WIDTH : constant := 3 * (Bars.ICON_BUTTON_SIZE + Bars.BUTTON_GAP) + 2 * Bars.BAR_PADDING;
   --  Right of the location field: bookmark, bookmarks, history.
   PAGE_BAR_WIDTH : constant := 3 * (Bars.ICON_BUTTON_SIZE + Bars.BUTTON_GAP) + 2 * Bars.BAR_PADDING;
   BOOKMARKS_PAGE : constant String := "about:bookmarks";
   HISTORY_PAGE : constant String := "about:history";
   FIELD_HEIGHT : constant := CuBit.UI_Metrics.Control_Height;
   STATUS_HEIGHT : constant := CuBit.UI_Metrics.Header_Height;
   BUSY_HEIGHT : constant := CuBit.UI.Busy_Bars.HEIGHT;
   BYTES_PER_PIXEL : constant := 4;
   --  The nav bar's buttons: back, forward, and Reload/Stop.
   RELOAD_BUTTON : constant := 3;

   --  Clicks this close in time and place count as one double click.
   DOUBLE_CLICK_MS : constant := 400;
   DOUBLE_CLICK_DISTANCE : constant := 4;
   --  A message (a page's alert) stays in the status line this long.
   MESSAGE_US : constant := 6_000_000;
   MESSAGE_BYTES : constant := 256;
   MICROSECONDS_PER_MILLISECOND : constant := 1_000;
   --  What a new tab shows: Ladybird's own new-tab page.
   NEW_TAB_PAGE : constant String := "about:newtab";

   type C_Text is access char_array;

   --  The menu bar's captions, made once (CuBit.UI.Menus holds accesses).
   type Caption_Table is array (Cmd.Command) of Bar_Menus.Text;
   Item_Captions : constant Caption_Table := [for Item in Cmd.Command => new String'(Cmd.Caption (Item))];
   type Title_Table is array (Cmd.Menu_Name) of Bar_Menus.Text;
   Menu_Titles : constant Title_Table := [for Item in Cmd.Menu_Name => new String'(Cmd.Menu_Title (Item))];

   --  The shortcuts the status line always shows, most useful first.
   type Command_List is array (Positive range <>) of Cmd.Command;
   Status_Hints : constant Command_List :=
     [Cmd.Open_Location, Cmd.New_Tab, Cmd.Close_Tab, Cmd.Go_Back, Cmd.Reload];

   type View_Record is record
      Tabs : Tab_Table;
      Count : Tab_Count := 0;
      Current : Tab_Count := 0;
      Keymap : Cmd.Map.Keymap;
      Nav_Bar, Page_Bar : Bars.Bar;
      --  The nav bar's third button: Stop while the page loads, else Reload.
      Showing_Stop : Boolean := False;
      --  The menu bar; a press that closed a menu also owns its release.
      Menu_Bar : Bar_Menus.Model;
      Menu_Bar_State : Bar_Menus.Menu_State;
      Menu_Block_Release : Boolean := False;
      Tips : Tooltips.Tip_Table;
      Tip : Tooltips.Tooltip;
      Modifiers : Reveal.State;
      Shown_Reveal : Keys.Modifier_Set := Keys.No_Modifiers;
      --  The location field: editing while focused, the URL otherwise.
      Field : Ed.Edit_State;
      Field_Focused : Boolean := False;
      --  The context menu, and what it was opened on.
      Menu : Menus.Model;
      Popup : Menus.Popup_State;
      Menu_Link : String (1 .. URL_BYTES) := [others => ' '];
      Menu_Link_Length : Natural range 0 .. URL_BYTES := 0;
      --  Layout (Render's last).
      Bounds, Menu_Row, Tab_Row, Tool_Row, Nav_Area, Page_Area, Field_Box, Busy_Box, Content, Status_Box : Rect;
      --  The page's size in device pixels: the content area at the
      --  window's density (Scale_N / Scale_D device pixels per logical).
      Content_W, Content_H : Natural := 0;
      Scale_N, Scale_D : Geometry.Component := 1;
      Damage : Rect;
      Copied : Boolean := False;
      --  A printable key down, held for the text it types (they arrive as
      --  two events, and the page wants one with its character).
      Pending : Event;
      Has_Pending : Boolean := False;
      --  The page holds the pointer from a press until its release.
      Page_Captured : Boolean := False;
      Page_Buttons : Unsigned_32 := 0;
      Last_Click_Ms : Unsigned_64 := 0;
      Click_X, Click_Y : Natural := 0;
      Clicks : Unsigned_32 := 0;
      Pressed_Close : Tab_Count := 0;
      Pressed_New : Boolean := False;
      Pointer_X, Pointer_Y : Natural := 0;
      Settings : Start_Settings;
      Hub_C, Theme_C, Log_C, Data_C : C_Text;
      Show_Latency : Boolean := False;
      Quit : Boolean := False;
      Message : String (1 .. MESSAGE_BYTES) := [others => ' '];
      Message_Length : Natural range 0 .. MESSAGE_BYTES := 0;
      Message_Until : Unsigned_64 := 0;
      Was_Loading : Boolean := False;
      --  A page's alert, confirm or prompt (window-modal), and its tab.
      Dialog : Dialogs.Dialog;
      Dialog_Tab : BC.Tab_ID := BC.NO_TAB;
      --  A key the dialog took types its character next: not the page's.
      Swallow_Text : Boolean := False;
   end record;

   function Now_Ms return Unsigned_64 is (BC.Now_Us / MICROSECONDS_PER_MILLISECOND);

   function Intersect (A, B : Rect) return Rect is
      X1 : constant Natural := Natural'Max (A.x, B.x);
      Y1 : constant Natural := Natural'Max (A.y, B.y);
      X2 : constant Natural := Natural'Min (A.x + A.w, B.x + B.w);
      Y2 : constant Natural := Natural'Min (A.y + A.h, B.y + B.h);
   begin
      return (if X2 > X1 and then Y2 > Y1 then (X1, Y1, X2 - X1, Y2 - Y1) else (others => 0));
   end Intersect;

   procedure Add_Damage (Damage : in out Rect; Area : Rect) is
   begin
      if not Is_Empty (Area) then
         Damage := (if Is_Empty (Damage) then Area else Union_Rect (Damage, Area));
      end if;
   end Add_Damage;

   function Overlaps (A, B : Rect) return Boolean is
     (A.x < B.x + B.w and then B.x < A.x + A.w and then A.y < B.y + B.h and then B.y < A.y + A.h);

   procedure Damage_Chrome (V : in out View_Record) is
   begin
      Add_Damage (V.Damage, V.Menu_Row);
      Add_Damage (V.Damage, V.Tab_Row);
      Add_Damage (V.Damage, V.Tool_Row);
      Add_Damage (V.Damage, V.Busy_Box);
      Add_Damage (V.Damage, V.Status_Box);
   end Damage_Chrome;

   function Active_Id (V : View_Record) return BC.Tab_ID is
     (if V.Current = 0 then BC.NO_TAB else V.Tabs (V.Current).Id);

   function Find (V : View_Record; Id : BC.Tab_ID) return Tab_Count is
   begin
      for K in 1 .. V.Count loop
         if V.Tabs (K).Id = Id then
            return K;
         end if;
      end loop;
      return 0;
   end Find;

   function C_Of (Text : String) return char_array renames BC.C_String;

   procedure Set_Message (V : in out View_Record; Text : String) is
      Length : constant Natural := Natural'Min (Text'Length, MESSAGE_BYTES);
   begin
      V.Message (1 .. Length) := Text (Text'First .. Text'First + Length - 1);
      V.Message_Length := Length;
      V.Message_Until := BC.Now_Us + MESSAGE_US;
      Add_Damage (V.Damage, V.Status_Box);
   end Set_Message;

   ---------------------------------------------------------------------------
   --  Tabs.
   ---------------------------------------------------------------------------
   ---------------------------------------------------------------------------
   --  Logical pixels (the window's layout) and device pixels (the page's).
   ---------------------------------------------------------------------------
   function Device_Width (V : View_Record) return Natural is
     (Geometry.Relative (V.Content.x, V.Content.w, V.Scale_N, V.Scale_D));
   function Device_Height (V : View_Record) return Natural is
     (Geometry.Relative (V.Content.y, V.Content.h, V.Scale_N, V.Scale_D));
   --  Position, a logical coordinate, from Origin in device pixels.
   function Device_Offset (V : View_Record; Origin, Position : Natural) return Integer is
     (Integer (Geometry.Edge (Position, V.Scale_N, V.Scale_D)) - Integer (Geometry.Edge (Origin, V.Scale_N, V.Scale_D)));
   --  A device distance in logical pixels (rounded down).
   function Logical_Of (V : View_Record; Device : Natural) return Natural is
     (Device * V.Scale_D / V.Scale_N);
   --  Device damage in the page as logical damage in the window, covering it.
   function Logical_Damage (V : View_Record; R : BC.Region) return Rect is
      First_X : constant Natural := Logical_Of (V, Natural (R.X));
      First_Y : constant Natural := Logical_Of (V, Natural (R.Y));
      Last_X : constant Natural := (Natural (R.X + R.W) * V.Scale_D + V.Scale_N - 1) / V.Scale_N;
      Last_Y : constant Natural := (Natural (R.Y + R.H) * V.Scale_D + V.Scale_N - 1) / V.Scale_N;
   begin
      return (V.Content.x + First_X, V.Content.y + First_Y, Last_X - First_X, Last_Y - First_Y);
   end Logical_Damage;

   procedure Refresh (V : in out View_Record; K : Tab_Index) is
      S : BC.Tab_State;
      T : Tab_Entry renames V.Tabs (K);
   begin
      if BC.State_Of (T.Id, S) = 0 then
         return;
      end if;
      T.Title_Length := Natural (S.Title_Bytes);
      T.Title (1 .. T.Title_Length) := BC.Text_Of (S.Title, S.Title_Bytes);
      T.URL_Length := Natural (S.URL_Bytes);
      T.URL (1 .. T.URL_Length) := BC.Text_Of (S.URL, S.URL_Bytes);
      T.URL_Cut := S.URL_Truncated /= 0;
      T.Hover_Length := Natural (S.Hover_Bytes);
      T.Hover (1 .. T.Hover_Length) := BC.Text_Of (S.Hover, S.Hover_Bytes);
      T.Loading := S.Loading /= 0;
      T.Can_Go_Back := S.Can_Go_Back /= 0;
      T.Can_Go_Forward := S.Can_Go_Forward /= 0;
      T.Crashed := S.Crashed /= 0;
      T.Bookmarked := S.Bookmarked /= 0;
      T.Cursor := S.Cursor;
      T.Frames := S.Frames;
   end Refresh;

   procedure Show_Tab (V : in out View_Record; K : Tab_Index) is
   begin
      V.Current := K;
      V.Has_Pending := False;
      BC.Show (V.Tabs (K).Id, (if V.Field_Focused then 0 else 1));
      if V.Content_W > 0 and then V.Content_H > 0 then
         BC.Resize (V.Tabs (K).Id, Integer_32 (V.Content_W), Integer_32 (V.Content_H));
      end if;
      Refresh (V, K);
      Damage_Chrome (V);
      Add_Damage (V.Damage, V.Content);
   end Show_Tab;

   procedure Add_Tab (V : in out View_Record; Id : BC.Tab_ID; Activate : Boolean) is
   begin
      if Id = BC.NO_TAB or else V.Count = MAXIMUM_TABS or else Find (V, Id) /= 0 then
         if Id /= BC.NO_TAB and then Find (V, Id) = 0 then
            Set_Message (V, "Too many tabs: close one first");
            BC.Close_Tab (Id);
         end if;
         return;
      end if;
      V.Count := V.Count + 1;
      V.Tabs (V.Count) := (Id => Id, others => <>);
      Refresh (V, V.Count);
      if Activate or else V.Current = 0 then
         Show_Tab (V, V.Count);
      else
         BC.Resize (Id, Integer_32 (Natural'Max (V.Content_W, 1)), Integer_32 (Natural'Max (V.Content_H, 1)));
         Add_Damage (V.Damage, V.Tab_Row);
      end if;
   end Add_Tab;

   procedure Open_Tab (V : in out View_Record; Text : String; Activate : Boolean) is
      Id : BC.Tab_ID;
   begin
      if V.Count = MAXIMUM_TABS then
         Set_Message (V, "Too many tabs: close one first");
         return;
      end if;
      Id := BC.New_Tab (C_Of (Text), Unsigned_32 (Text'Length), Integer_32 (Natural'Max (V.Content_W, 1)),
                        Integer_32 (Natural'Max (V.Content_H, 1)));
      if Id = BC.NO_TAB then
         Set_Message (V, "The browser could not open a tab");
         return;
      end if;
      Add_Tab (V, Id, Activate);
   end Open_Tab;

   procedure Focus_Location (V : in out View_Record) is
      Accepted : Boolean;
      T : constant Tab_Entry := (if V.Current = 0 then (others => <>) else V.Tabs (V.Current));
      Shown : constant Natural :=
        Client_Text_Encoding.Whole_Characters (T.URL (1 .. T.URL_Length), Ed.Capacity);
   begin
      Ed.Initialize (V.Field, T.URL (1 .. Shown), Accepted);
      Ed.Select_All (V.Field);
      V.Field_Focused := True;
      if V.Current /= 0 then
         BC.Show (Active_Id (V), 0);
      end if;
      Add_Damage (V.Damage, V.Tool_Row);
   end Focus_Location;

   procedure Focus_Page (V : in out View_Record) is
   begin
      if V.Field_Focused then
         V.Field_Focused := False;
         Add_Damage (V.Damage, V.Tool_Row);
      end if;
      if V.Current /= 0 then
         BC.Show (Active_Id (V), 1);
      end if;
   end Focus_Page;

   procedure Close_Tab (V : in out View_Record; K : Tab_Index) is
   begin
      --  Its dialog goes with it (the page is gone).
      if Dialogs.Is_Open (V.Dialog) and then V.Dialog_Tab = V.Tabs (K).Id then
         Add_Damage (V.Damage, Dialogs.Area (V.Dialog));
         Dialogs.Close (V.Dialog);
         V.Dialog_Tab := BC.NO_TAB;
      end if;
      BC.Close_Tab (V.Tabs (K).Id);
      for J in K .. V.Count - 1 loop
         V.Tabs (J) := V.Tabs (J + 1);
      end loop;
      V.Count := V.Count - 1;
      Damage_Chrome (V);
      Add_Damage (V.Damage, V.Content);
      if V.Count = 0 then
         --  The window stays: a fresh tab, as a person closing the last
         --  one usually wants to go somewhere else.
         V.Current := 0;
         Open_Tab (V, NEW_TAB_PAGE, Activate => True);
         Focus_Location (V);
      elsif V.Current > V.Count or else V.Current > K or else V.Current = K then
         Show_Tab (V, (if V.Current > K then V.Current - 1 else Natural'Min (K, V.Count)));
      end if;
   end Close_Tab;

   ---------------------------------------------------------------------------
   --  Commands.
   ---------------------------------------------------------------------------
   procedure Run (V : in out View_Record; Item : Cmd.Command) is
      Id : constant BC.Tab_ID := Active_Id (V);
   begin
      case Item is
         when Cmd.Go_Back =>
            if Id /= BC.NO_TAB then BC.Go_Back (Id); end if;
         when Cmd.Go_Forward =>
            if Id /= BC.NO_TAB then BC.Go_Forward (Id); end if;
         when Cmd.Reload =>
            if Id /= BC.NO_TAB then BC.Reload (Id); end if;
         when Cmd.Stop =>
            if Id /= BC.NO_TAB then BC.Stop_Loading (Id); end if;
         when Cmd.Open_Location =>
            Focus_Location (V);
         when Cmd.New_Tab =>
            Open_Tab (V, NEW_TAB_PAGE, Activate => True);
            Focus_Location (V);
         when Cmd.Close_Tab =>
            if V.Current /= 0 then Close_Tab (V, V.Current); end if;
         when Cmd.Next_Tab =>
            if V.Count > 1 then Show_Tab (V, V.Current mod V.Count + 1); end if;
         when Cmd.Previous_Tab =>
            if V.Count > 1 then Show_Tab (V, (if V.Current = 1 then V.Count else V.Current - 1)); end if;
         when Cmd.Zoom_In =>
            if Id /= BC.NO_TAB then BC.Zoom (Id, 1); end if;
         when Cmd.Zoom_Out =>
            if Id /= BC.NO_TAB then BC.Zoom (Id, -1); end if;
         when Cmd.Zoom_Reset =>
            if Id /= BC.NO_TAB then BC.Zoom (Id, 0); end if;
         when Cmd.Show_Latency =>
            V.Show_Latency := not V.Show_Latency;
            Add_Damage (V.Damage, V.Status_Box);
         when Cmd.Quit =>
            V.Quit := True;
         when Cmd.Open_Link_In_New_Tab =>
            if Id /= BC.NO_TAB then BC.Open_Context_Link (Id); end if;
         when Cmd.Copy_Link =>
            if V.Settings.Write_Clipboard /= null and then V.Menu_Link_Length > 0 then
               V.Settings.Write_Clipboard (V.Menu_Link (1 .. V.Menu_Link_Length));
            end if;
         when Cmd.Copy_Selection =>
            if Id /= BC.NO_TAB then BC.Copy_Selection (Id); end if;
         when Cmd.Paste =>
            if Id /= BC.NO_TAB then BC.Paste (Id); end if;
         when Cmd.Cut_Selection =>
            if Id /= BC.NO_TAB then BC.Cut_Selection (Id); end if;
         --  The page's edits, not the location field's.
         when Cmd.Undo =>
            if Id /= BC.NO_TAB and then not V.Field_Focused then BC.Undo (Id); end if;
         when Cmd.Redo =>
            if Id /= BC.NO_TAB and then not V.Field_Focused then BC.Redo (Id); end if;
         when Cmd.Select_All =>
            if Id /= BC.NO_TAB then BC.Select_All (Id); end if;
         when Cmd.Bookmark_Page =>
            if Id /= BC.NO_TAB then BC.Toggle_Bookmark (Id); end if;
         when Cmd.Show_Bookmarks =>
            Open_Tab (V, BOOKMARKS_PAGE, Activate => True);
         when Cmd.Show_History =>
            Open_Tab (V, HISTORY_PAGE, Activate => True);
      end case;
   end Run;

   procedure Open_Context_Menu (V : in out View_Record; N : BC.Notice) is
      Link : constant Boolean := (N.Flags and BC.CONTEXT_LINK) /= 0;
      T : constant Tab_Entry := (if V.Current = 0 then (others => <>) else V.Tabs (V.Current));
      procedure Add (Item : Cmd.Command; Enabled : Boolean := True) is
         Hint : constant Keys.Chord :=
           (if Cmd.Standard_Hint (Item) /= Keys.No_Chord then Cmd.Standard_Hint (Item)
            else Cmd.Map.Hint (V.Keymap, Item));
      begin
         Menus.Add (V.Menu, Menus.ROOT, Cmd.Caption (Item), Cmd.Command'Pos (Item) + 1, Hint, Enabled,
                    Has_Icon => Cmd.Picture (Item) /= CuBit.UI.Icons.File, Picture => Cmd.Picture (Item));
      end Add;
   begin
      Menus.Clear (V.Menu);
      V.Menu_Link_Length := (if Link then Natural (N.Text_Bytes) else 0);
      V.Menu_Link (1 .. V.Menu_Link_Length) := BC.Text_Of (N.Text, Unsigned_32 (V.Menu_Link_Length));
      if Link then
         Add (Cmd.Open_Link_In_New_Tab);
         Add (Cmd.Copy_Link);
         Menus.Add_Separator (V.Menu, Menus.ROOT);
      end if;
      Add (Cmd.Go_Back, T.Can_Go_Back);
      Add (Cmd.Go_Forward, T.Can_Go_Forward);
      Add (Cmd.Reload);
      Menus.Add_Separator (V.Menu, Menus.ROOT);
      Add (Cmd.Cut_Selection, (N.Flags and BC.CONTEXT_EDITABLE) /= 0 and then (N.Flags and BC.CONTEXT_SELECTION) /= 0);
      Add (Cmd.Copy_Selection, (N.Flags and BC.CONTEXT_SELECTION) /= 0);
      Add (Cmd.Paste, (N.Flags and BC.CONTEXT_EDITABLE) /= 0);
      Add (Cmd.Select_All);
      Menus.Open (V.Popup, V.Menu, V.Content.x + Logical_Of (V, Natural (Integer_32'Max (N.X, 0))),
                  V.Content.y + Logical_Of (V, Natural (Integer_32'Max (N.Y, 0))), V.Bounds);
      Add_Damage (V.Damage, Menus.Covered (V.Popup));
   end Open_Context_Menu;

   procedure Menu_Chosen (V : in out View_Record; Chosen : Menus.Command) is
   begin
      if Chosen /= Menus.NO_COMMAND then
         Run (V, Cmd.Command'Val (Chosen - 1));
      end if;
   end Menu_Chosen;

   --  The open dialog's answer, to the page that asked.
   procedure Answer (V : in out View_Record; Result : Dialogs.Answer) is
      use type Dialogs.Answer, Dialogs.Dialog_Kind;
      Accepted : constant Integer_32 := (if Result = Dialogs.Accepted then 1 else 0);
   begin
      if Result = Dialogs.No_Answer or else V.Dialog_Tab = BC.NO_TAB then
         return;
      end if;
      if Dialogs.Kind_Of (V.Dialog) = Dialogs.Prompt then
         declare
            Text : constant String := Dialogs.Response (V.Dialog);
         begin
            BC.Answer_Prompt (V.Dialog_Tab, Accepted, C_Of (Text), Unsigned_32 (Text'Length));
         end;
      else
         BC.Answer_Dialog (V.Dialog_Tab, Accepted);
      end if;
      V.Dialog_Tab := BC.NO_TAB;
   end Answer;

   --  Who a page dialog is from: its origin's host ("example.com says"),
   --  never the page's own title, which could claim to be anyone; a page
   --  with no host (data:, about:, a file) is "This page".
   function Speaker (URL : String) return String is
      SEPARATOR : constant String := "://";
      Start : Natural := 0;
      Stop : Natural;
   begin
      for I in URL'First .. URL'Last - SEPARATOR'Length + 1 loop
         exit when URL (I) = '/' or else URL (I) = '?' or else URL (I) = '#';
         if URL (I .. I + SEPARATOR'Length - 1) = SEPARATOR then
            Start := I + SEPARATOR'Length;
            exit;
         end if;
      end loop;
      if Start = 0 then
         return "This page says";
      end if;
      Stop := Start;
      while Stop <= URL'Last and then URL (Stop) not in '/' | '?' | '#' loop
         Stop := Stop + 1;
      end loop;
      --  Credentials before the host are not who it is from.
      for I in reverse Start .. Stop - 1 loop
         if URL (I) = '@' then
            Start := I + 1;
            exit;
         end if;
      end loop;
      return (if Stop > Start then URL (Start .. Stop - 1) & " says" else "This page says");
   end Speaker;

   procedure Open_Dialog (V : in out View_Record; N : BC.Notice) is
      Kind : constant Dialogs.Dialog_Kind :=
        (case N.Flags is
           when BC.DIALOG_CONFIRM => Dialogs.Confirm,
           when BC.DIALOG_PROMPT => Dialogs.Prompt,
           when others => Dialogs.Alert);
      K : constant Tab_Count := Find (V, N.Tab);
   begin
      --  One at a time: a newer page dialog cancels the one still open.
      if Dialogs.Is_Open (V.Dialog) then
         Add_Damage (V.Damage, Dialogs.Area (V.Dialog));
         Answer (V, Dialogs.Cancelled);
      end if;
      if K /= 0 and then K /= V.Current then
         Show_Tab (V, K);
      end if;
      Dialogs.Open
        (V.Dialog, Kind,
         (if K = 0 then "This page says" else Speaker (V.Tabs (K).URL (1 .. V.Tabs (K).URL_Length))),
         BC.Text_Of (N.Text, N.Text_Bytes), BC.Text_Of (N.Detail, N.Detail_Bytes));
      V.Dialog_Tab := N.Tab;
      Dialogs.Layout (V.Dialog, V.Bounds);
      Add_Damage (V.Damage, Dialogs.Area (V.Dialog));
   end Open_Dialog;

   ---------------------------------------------------------------------------
   --  Input to the page.
   ---------------------------------------------------------------------------
   function Modifier_Bits (Shift, Control, Alt : Boolean) return Unsigned_32 is
     ((if Shift then BC.MOD_SHIFT else 0) or (if Control then BC.MOD_CTRL else 0)
      or (if Alt then BC.MOD_ALT else 0));

   --  Keys whose press types a character (without Ctrl or Alt).
   function Types_Text (Item : Keys.Key) return Boolean is
     (Item in Keys.Digit_1 .. Keys.Equals | Keys.Q .. Keys.Right_Bracket | Keys.A .. Keys.Grave
            | Keys.Backslash .. Keys.Slash | Keys.Keypad_Multiply | Keys.Space | Keys.Keypad_Minus
            | Keys.Keypad_Plus);

   --  The first code point of UTF-8 text, and how many bytes it took.
   procedure First_Code_Point (Text : String; Code : out Unsigned_32; Bytes : out Natural) is
      LEAD_2 : constant := 16#C0#;
      LEAD_3 : constant := 16#E0#;
      LEAD_4 : constant := 16#F0#;
      CONTINUATION : constant := 16#3F#;
      function B (K : Natural) return Unsigned_32 is (Character'Pos (Text (Text'First + K)));
      First : constant Unsigned_32 := B (0);
   begin
      if First < LEAD_2 or else Text'Length < 2 then
         Code := First;
         Bytes := 1;
      elsif First < LEAD_3 or else Text'Length < 3 then
         Code := Shift_Left (First and 16#1F#, 6) or (B (1) and CONTINUATION);
         Bytes := 2;
      elsif First < LEAD_4 or else Text'Length < 4 then
         Code := Shift_Left (First and 16#0F#, 12) or Shift_Left (B (1) and CONTINUATION, 6)
           or (B (2) and CONTINUATION);
         Bytes := 3;
      else
         Code := Shift_Left (First and 16#07#, 18) or Shift_Left (B (1) and CONTINUATION, 12)
           or Shift_Left (B (2) and CONTINUATION, 6) or (B (3) and CONTINUATION);
         Bytes := 4;
      end if;
   end First_Code_Point;

   procedure Send_Key (V : View_Record; E : Event; Down : Boolean; Code_Point : Unsigned_32) is
   begin
      if V.Current = 0 then
         return;
      end if;
      BC.Key (Active_Id (V),
              (Action => (if Down then BC.Key_Down else BC.Key_Up),
               Scancode => Unsigned_32 (Keys.Set1_Of (E.Key).Code),
               Modifiers => Modifier_Bits (E.Shift, E.Control, E.Alt),
               Code_Point => Code_Point,
               Repeat => (if E.Repeat then 1 else 0),
               Reserved => 0,
               Stamp_Us => E.Stamp_Us,
               Tag => E.Serial));
   end Send_Key;

   procedure Flush_Pending (V : in out View_Record) is
   begin
      if V.Has_Pending then
         V.Has_Pending := False;
         Send_Key (V, V.Pending, Down => True, Code_Point => 0);
      end if;
   end Flush_Pending;

   procedure Page_Pointer
     (V : in out View_Record; E : Event; Action : BC.Pointer_Action; Button : Unsigned_32)
   is
      --  Device pixels from the content area's corner.
      X : constant Integer := Device_Offset (V, V.Content.x, E.X);
      Y : constant Integer := Device_Offset (V, V.Content.y, E.Y);
   begin
      if V.Current = 0 then
         return;
      end if;
      BC.Pointer (Active_Id (V),
                  (Action => Action, Button => Button, Buttons => V.Page_Buttons,
                   Modifiers => Modifier_Bits (E.Shift, E.Control, E.Alt),
                   X => Integer_32 (X), Y => Integer_32 (Y),
                   Wheel_Notches => Integer_32 (E.Steps),
                   Click_Count => (if Action in BC.Pointer_Down | BC.Pointer_Up then V.Clicks else 0),
                   Stamp_Us => E.Stamp_Us,
                   Tag => E.Serial));
   end Page_Pointer;

   function Button_Bit (Item : Button_Kind) return Unsigned_32 is
     (case Item is
        when Primary => BC.BUTTON_PRIMARY,
        when Secondary => BC.BUTTON_SECONDARY,
        when Middle => BC.BUTTON_MIDDLE);

   ---------------------------------------------------------------------------
   --  The tab strip's geometry.
   ---------------------------------------------------------------------------
   function Tab_Box (V : View_Record; K : Tab_Index) return Rect is (Strips.Tab_Rect (V.Tab_Row, V.Count, K));
   function Close_Box (V : View_Record; K : Tab_Index) return Rect is (Strips.Close_Rect (V.Tab_Row, V.Count, K));
   function New_Tab_Box (V : View_Record) return Rect is (Strips.New_Tab_Rect (V.Tab_Row, V.Count));
   function Tab_At (V : View_Record; X, Y : Natural) return Tab_Count is (Strips.Tab_At (V.Tab_Row, V.Count, X, Y));

   ---------------------------------------------------------------------------
   --  The menu bar.
   ---------------------------------------------------------------------------
   function Build_Menu_Bar (V : View_Record) return Bar_Menus.Model is
      R : Bar_Menus.Model;
   begin
      for Menu in Cmd.Menu_Name loop
         R.Menu_Count := R.Menu_Count + 1;
         R.Menus (R.Menu_Count) :=
           (Caption => Menu_Titles (Menu), Mnemonic => Bar_Menus.Mnemonic_Letter (Cmd.Menu_Mnemonic (Menu)));
         for E of Cmd.MENU_LAYOUT loop
            if E.Menu = Menu then
               if E.Separated then
                  R.Item_Count := R.Item_Count + 1;
                  R.Items (R.Item_Count) := (Parent => R.Menu_Count, Separator => True, others => <>);
               end if;
               R.Item_Count := R.Item_Count + 1;
               R.Items (R.Item_Count) :=
                 (Parent => R.Menu_Count, Caption => Item_Captions (E.Item),
                  Hint => (if Cmd.Standard_Hint (E.Item) /= Keys.No_Chord then Cmd.Standard_Hint (E.Item)
                           else Cmd.Map.Hint (V.Keymap, E.Item)),
                  Shade => Cmd.Shade (E.Item), Mnemonic => Cmd.Mnemonic (E.Item),
                  Command => Cmd.Command'Pos (E.Item) + 1, Enabled => Cmd.Enabled (E.Item),
                  Checked => Cmd.Checked (E.Item), Separator => False);
            end if;
         end loop;
      end loop;
      return R;
   end Build_Menu_Bar;

   function Menu_Popup_Width (V : View_Record) return Positive is (Bar_Menus.Required_Width (V.Menu_Bar));

   --  What the menu bar covers now: its row and any open menu.
   function Menu_Cover (V : View_Record) return Rect is
      Popup : constant Rect :=
        Bar_Menus.Popup_Bounds (V.Menu_Bar_State, V.Menu_Bar, V.Menu_Row, V.Bounds, Menu_Popup_Width (V),
                                MENU_ROW_HEIGHT);
   begin
      return (if Is_Empty (Popup) then V.Menu_Row else Union_Rect (V.Menu_Row, Popup));
   end Menu_Cover;

   procedure Layout (V : in out View_Record; Bounds : Rect) is
      Top : constant Natural := Bounds.y;
      Bottom : constant Natural := Bounds.y + Bounds.h;
      Content_Top : constant Natural := Top + MENU_BAR_HEIGHT + TAB_ROW_HEIGHT + TOOL_ROW_HEIGHT + BUSY_HEIGHT;
      Content_Bottom : constant Natural := (if Bottom > STATUS_HEIGHT then Bottom - STATUS_HEIGHT else 0);
      Field_X : constant Natural := Bounds.x + M_S + NAV_BAR_WIDTH + M_S;
      Bar_Height : constant Natural := Bars.Height (V.Nav_Bar, V.Keymap, NAV_BAR_WIDTH, Keys.No_Modifiers);
      --  The toolbar's rule along the row's bottom.
      RULE : constant := 1;
   begin
      V.Bounds := Bounds;
      V.Menu_Row := (Bounds.x, Top, Bounds.w, MENU_BAR_HEIGHT);
      V.Tab_Row := (Bounds.x, Top + MENU_BAR_HEIGHT, Bounds.w, TAB_ROW_HEIGHT);
      V.Tool_Row := (Bounds.x, V.Tab_Row.y + TAB_ROW_HEIGHT, Bounds.w, TOOL_ROW_HEIGHT);
      --  One toolbar row (its face and rule span the window) holds the two
      --  bars, each as tall as it needs, and the field, all centred above
      --  the rule.
      V.Nav_Area := (Bounds.x + M_S, V.Tool_Row.y + (TOOL_ROW_HEIGHT - RULE - Bar_Height) / 2,
                     NAV_BAR_WIDTH, Bar_Height);
      V.Page_Area :=
        ((if Bounds.w > PAGE_BAR_WIDTH + M_S then Bounds.x + Bounds.w - PAGE_BAR_WIDTH - M_S else Bounds.x),
         V.Nav_Area.y, PAGE_BAR_WIDTH, Bar_Height);
      V.Field_Box := (Field_X, V.Tool_Row.y + (TOOL_ROW_HEIGHT - RULE - FIELD_HEIGHT) / 2,
                      (if V.Page_Area.x > Field_X + M_S then V.Page_Area.x - Field_X - M_S else 0),
                      FIELD_HEIGHT);
      V.Busy_Box := (Bounds.x, V.Tool_Row.y + TOOL_ROW_HEIGHT, Bounds.w, BUSY_HEIGHT);
      V.Content := (Bounds.x, Content_Top, Bounds.w,
                    (if Content_Bottom > Content_Top then Content_Bottom - Content_Top else 0));
      V.Status_Box := (Bounds.x, Content_Bottom, Bounds.w, Bottom - Content_Bottom);
      if Device_Width (V) /= V.Content_W or else Device_Height (V) /= V.Content_H then
         V.Content_W := Device_Width (V);
         V.Content_H := Device_Height (V);
         if V.Content_W > 0 and then V.Content_H > 0 then
            for K in 1 .. V.Count loop
               BC.Resize (V.Tabs (K).Id, Integer_32 (V.Content_W), Integer_32 (V.Content_H));
            end loop;
         end if;
      end if;
   end Layout;

   ---------------------------------------------------------------------------
   --  Public operations.
   ---------------------------------------------------------------------------
   procedure Initialize
     (State : in out View_State; Settings : Start_Settings; Start_Text : String; Width, Height : Positive;
      Started : out Boolean)
   is
      Refused : Natural;
   begin
      State.Data := new View_Record;
      declare
         V : View_Record renames State.Data.all;
         function Text (S : access constant String) return C_Text is
           (if S = null then null else new char_array'(BC.C_String (S.all)));
      begin
         V.Settings := Settings;
         V.Hub_C := Text (Settings.Hub_Path);
         V.Theme_C := Text (Settings.Theme_Path);
         V.Log_C := Text (Settings.Latency_Log);
         V.Data_C := Text (Settings.Data_Directory);
         Browser_Commands.Load_Defaults (V.Keymap, Refused);
         Bars.Clear (V.Nav_Bar, TOOL_FIRST, Bars.Plain_Style);
         Bars.Add_Command (V.Nav_Bar, Cmd.Go_Back, Bars.Icon_Only);
         Bars.Add_Command (V.Nav_Bar, Cmd.Go_Forward, Bars.Icon_Only);
         Bars.Add_Command (V.Nav_Bar, Cmd.Reload, Bars.Icon_Only);
         Bars.Clear (V.Page_Bar, PAGE_TOOL_FIRST, Bars.Plain_Style);
         Bars.Add_Command (V.Page_Bar, Cmd.Bookmark_Page, Bars.Icon_Only);
         Bars.Add_Command (V.Page_Bar, Cmd.Show_Bookmarks, Bars.Icon_Only);
         Bars.Add_Command (V.Page_Bar, Cmd.Show_History, Bars.Icon_Only);
         V.Menu_Bar := Build_Menu_Bar (V);
         Layout (V, (0, 0, Width, Height));
         Started := BC.Start
           ((Hub_Path => (if V.Hub_C = null then System.Null_Address else V.Hub_C.all'Address),
             Arguments => System.Null_Address,
             Argument_Count => 0,
             Dark => (if Settings.Dark then 1 else 0),
             Theme_Path => (if V.Theme_C = null then System.Null_Address else V.Theme_C.all'Address),
             Wake => Settings.Wake,
             Wake_Context => Settings.Wake_Context,
             Latency_Log => (if V.Log_C = null then System.Null_Address else V.Log_C.all'Address),
             Frames_Per_Second => double (Settings.Frames_Per_Second),
             Data_Directory => (if V.Data_C = null then System.Null_Address else V.Data_C.all'Address))) /= 0;
         if Started then
            Open_Tab (V, Start_Text, Activate => True);
            if Start_Text'Length = 0 then
               Focus_Location (V);
            end if;
         end if;
         V.Damage := V.Bounds;
      end;
   end Initialize;

   procedure Handle_Location_Key (V : in out View_Record; E : Event) is
      Changed : Boolean := False;
      Chord : constant Keys.Chord :=
        (Modifiers => [Keys.Shift => E.Shift, Keys.Ctrl => E.Control, Keys.Alt => E.Alt, others => False],
         Pressed => E.Key);
   begin
      if Chord = (Keys.Ctrl + Keys.A) then
         Ed.Select_All (V.Field);
      elsif Chord = (Keys.Ctrl + Keys.C) or else Chord = (Keys.Ctrl + Keys.X) then
         if V.Settings.Write_Clipboard /= null and then Ed.Selected_Text (V.Field)'Length > 0 then
            V.Settings.Write_Clipboard (Ed.Selected_Text (V.Field));
            if E.Key = Keys.X then
               Ed.Backspace (V.Field, Changed);
            end if;
         end if;
      elsif Chord = (Keys.Ctrl + Keys.V) then
         if V.Settings.Read_Clipboard /= null then
            declare
               Text : String (1 .. Ed.Capacity);
               Last : Natural;
            begin
               V.Settings.Read_Clipboard (Text, Last);
               --  One line: line breaks and other controls drop out.
               for K in 1 .. Last loop
                  if Character'Pos (Text (K)) < Character'Pos (' ') then
                     Text (K) := ' ';
                  end if;
               end loop;
               Ed.Insert (V.Field, Text (1 .. Last), Changed);
            end;
         end if;
      else
         case E.Key is
            when Keys.Enter =>
               declare
                  Typed : constant String := Ed.Content (V.Field);
                  T : constant Tab_Entry := (if V.Current = 0 then (others => <>) else V.Tabs (V.Current));
               begin
                  --  The page's own address, unedited, but longer than the
                  --  window was told: go to the page itself again.
                  if V.Current /= 0 and then T.URL_Cut and then Typed'Length <= T.URL_Length
                    and then Typed = T.URL (1 .. Typed'Length)
                  then
                     BC.Reload (Active_Id (V));
                  elsif V.Current = 0 then
                     Open_Tab (V, Typed, Activate => True);
                  else
                     BC.Load (Active_Id (V), C_Of (Typed), Unsigned_32 (Typed'Length));
                  end if;
                  Focus_Page (V);
               end;
            when Keys.Escape =>
               Focus_Page (V);
            when Keys.Backspace =>
               Ed.Backspace (V.Field, Changed);
            when Keys.Delete =>
               Ed.Delete_Forward (V.Field, Changed);
            when Keys.Left =>
               Ed.Move (V.Field, (if E.Control then Ed.Move_Word_Left else Ed.Move_Left), E.Shift);
            when Keys.Right =>
               Ed.Move (V.Field, (if E.Control then Ed.Move_Word_Right else Ed.Move_Right), E.Shift);
            when Keys.Home =>
               Ed.Move (V.Field, Ed.Move_Start, E.Shift);
            when Keys.End_Key =>
               Ed.Move (V.Field, Ed.Move_End, E.Shift);
            when Keys.Tab =>
               Focus_Page (V);
            when others =>
               null;
         end case;
      end if;
      Add_Damage (V.Damage, V.Tool_Row);
   end Handle_Location_Key;

   procedure Handle_Key (V : in out View_Record; E : Event) is
      Chord : constant Keys.Chord :=
        (Modifiers => [Keys.Shift => E.Shift, Keys.Ctrl => E.Control, Keys.Alt => E.Alt, others => False],
         Pressed => E.Key);
      Found : Boolean;
      Item : Cmd.Command;
      Chosen : Menus.Command;
      Handled : Boolean;
      Flash_Damage, Tip_Damage : Rect;
   begin
      Reveal.Key_Event (V.Modifiers, E.Key, True, Chord.Modifiers, Now_Ms);
      --  The text a key types comes right after it: a new key means the
      --  last one's has come or never will.
      V.Swallow_Text := False;
      Tooltips.Dismiss (V.Tip, Tip_Damage);
      Add_Damage (V.Damage, Tip_Damage);
      --  A dialog takes every key while it is open.
      if Dialogs.Is_Open (V.Dialog) then
         declare
            Result : Dialogs.Answer;
         begin
            Add_Damage (V.Damage, Dialogs.Area (V.Dialog));
            Dialogs.Handle_Key (V.Dialog, Chord, Result);
            Answer (V, Result);
            --  Space pressed a button and closed it: its " " is not the page's.
            V.Swallow_Text := not Dialogs.Is_Open (V.Dialog) and then Types_Text (E.Key);
         end;
         return;
      end if;
      --  The menu bar: F10, Alt + a title's letter, and keys while a menu
      --  is open (CuBit.UI.Menus).
      declare
         Bar_Chosen : Natural;
         Bar_Handled : Boolean;
         Was_Cues : constant Boolean := Bar_Menus.Cues_Shown (V.Menu_Bar_State);
      begin
         Add_Damage (V.Damage, Menu_Cover (V));
         Bar_Menus.Set_Alt_Held (V.Menu_Bar_State, E.Alt);
         V.Menu_Bar := Build_Menu_Bar (V);
         Bar_Menus.Handle_Chord (V.Menu_Bar_State, V.Menu_Bar, Chord, Bar_Chosen, Bar_Handled);
         if Bar_Handled or else Was_Cues /= Bar_Menus.Cues_Shown (V.Menu_Bar_State) then
            Add_Damage (V.Damage, Menu_Cover (V));
         end if;
         if Bar_Chosen /= 0 then
            Run (V, Cmd.Command'Val (Bar_Chosen - 1));
         end if;
         if Bar_Handled then
            --  A letter that picked an item types nothing after it.
            V.Swallow_Text := Types_Text (E.Key);
            return;
         end if;
      end;
      if Menus.Is_Open (V.Popup) then
         Add_Damage (V.Damage, Menus.Covered (V.Popup));
         Menus.Handle_Chord (V.Popup, V.Menu, Chord, Chosen, Handled);
         Menu_Chosen (V, Chosen);
         if Handled then
            return;
         end if;
      end if;
      if Keys.Is_Modifier_Key (E.Key) then
         --  The page sees modifiers go down (key events with no text).
         if not V.Field_Focused then
            Flush_Pending (V);
            Send_Key (V, E, Down => True, Code_Point => 0);
         end if;
         return;
      end if;
      Cmd.Map.Find (V.Keymap, Chord, Found, Item);
      if Found and then not Cmd.Page_First (Item) then
         Reveal.Note_Use (V.Modifiers);
         Bars.Flash (V.Nav_Bar, V.Keymap, Chord, Now_Ms, Flash_Damage);
         Add_Damage (V.Damage, Flash_Damage);
         Bars.Flash (V.Page_Bar, V.Keymap, Chord, Now_Ms, Flash_Damage);
         Add_Damage (V.Damage, Flash_Damage);
         if Cmd.Enabled (Item) then
            Run (V, Item);
         end if;
         return;
      end if;
      if V.Field_Focused then
         Handle_Location_Key (V, E);
         return;
      end if;
      --  The page's Edit commands (the toolkit's standard chords), as the
      --  window's: the page asks the window's clipboard through the Hub.
      Cmd.Find_Standard (Chord, Found, Item);
      if Found then
         Flush_Pending (V);
         Run (V, Item);
      else
         Flush_Pending (V);
         if Types_Text (E.Key) and then not E.Control and then not E.Alt then
            --  Its character comes as the next event.
            V.Pending := E;
            V.Has_Pending := True;
         else
            Send_Key (V, E, Down => True, Code_Point => 0);
         end if;
      end if;
   end Handle_Key;

   procedure Handle_Text (V : in out View_Record; E : Event) is
      Text : constant String := E.Text (1 .. E.Text_Length);
      Code : Unsigned_32;
      Bytes : Natural;
      Changed : Boolean;
   begin
      if Text'Length = 0 or else (E.Control or else E.Alt) then
         return;
      end if;
      if Dialogs.Is_Open (V.Dialog) then
         --  Its field's (a prompt's; the others ignore it).
         Dialogs.Handle_Text (V.Dialog, Text);
         Add_Damage (V.Damage, Dialogs.Area (V.Dialog));
         return;
      elsif V.Swallow_Text then
         V.Swallow_Text := False;
         return;
      end if;
      if Menus.Is_Open (V.Popup) or else Bar_Menus.Is_Open (V.Menu_Bar_State) then
         return;
      elsif V.Field_Focused then
         Ed.Insert (V.Field, Text, Changed);
         Add_Damage (V.Damage, V.Tool_Row);
      elsif V.Current /= 0 then
         First_Code_Point (Text, Code, Bytes);
         if V.Has_Pending then
            --  The key that typed it, with its character.
            V.Has_Pending := False;
            Send_Key (V, V.Pending, Down => True, Code_Point => Code);
            if Bytes < Text'Length then
               declare
                  Rest : constant String := Text (Text'First + Bytes .. Text'Last);
               begin
                  BC.Commit_Text (Active_Id (V), C_Of (Rest), Unsigned_32 (Rest'Length), E.Stamp_Us);
               end;
            end if;
         else
            --  Text without a key: an input method's.
            BC.Commit_Text (Active_Id (V), C_Of (Text), Unsigned_32 (Text'Length), E.Stamp_Us);
         end if;
      end if;
   end Handle_Text;

   procedure Handle_Pointer (V : in out View_Record; E : Event; Map : in out Controls.Control_Map) is
      Chosen : Menus.Command;
      Handled : Boolean;
      Tip_Damage : Rect;
      In_Content : constant Boolean := Point_In_Rect (E.X, E.Y, V.Content);
      Found : Boolean;
      Item : Cmd.Command;
   begin
      if Dialogs.Is_Open (V.Dialog) then
         --  Modal: the dialog takes the pointer, wherever it is.
         declare
            Result : Dialogs.Answer;
         begin
            Add_Damage (V.Damage, Dialogs.Area (V.Dialog));
            if E.Button = Primary then
               Dialogs.Handle_Pointer (V.Dialog, E.Action, E.X, E.Y, Result);
               Answer (V, Result);
            end if;
         end;
         return;
      end if;
      --  The menu bar: its titles, an open menu, and the press that closed
      --  one (its release is the menu's too, not the control's under it).
      declare
         Target : constant Controls.Control_ID := Controls.Hit (Map, E.X, E.Y);
         Ours : constant Boolean := Bar_Menus.Is_Menu_Control (MENU_BASE, Target);
         Was_Open : constant Boolean := Bar_Menus.Is_Open (V.Menu_Bar_State);
         Bar_Chosen : Natural;
         Bar_Handled : Boolean;
      begin
         if E.Action = Controls.Pointer_Release and then V.Menu_Block_Release then
            V.Menu_Block_Release := False;
            Bars.Take_Chosen (V.Nav_Bar, Map, V.Keymap, Found, Item);
            Bars.Take_Chosen (V.Page_Bar, Map, V.Keymap, Found, Item);
            return;
         end if;
         if (Was_Open or else Ours or else Bar_Menus.Hot_Title (V.Menu_Bar_State) /= 0)
           and then (E.Button = Primary or else E.Action = Controls.Pointer_Move)
         then
            Add_Damage (V.Damage, Menu_Cover (V));
            V.Menu_Bar := Build_Menu_Bar (V);
            if E.Action = Controls.Pointer_Press and then Was_Open and then not Ours then
               V.Menu_Block_Release := True;
            end if;
            Bar_Menus.Handle_Pointer
              (V.Menu_Bar_State, V.Menu_Bar, Map, MENU_BASE, Target, E.Action, Bar_Chosen, Bar_Handled);
            Add_Damage (V.Damage, Menu_Cover (V));
            if Bar_Chosen /= 0 then
               Run (V, Cmd.Command'Val (Bar_Chosen - 1));
            end if;
            if Bar_Handled or else Was_Open or else (Ours and then E.Action /= Controls.Pointer_Move) then
               return;
            end if;
         end if;
      end;
      if Menus.Is_Open (V.Popup) and then E.Button = Primary then
         Add_Damage (V.Damage, Menus.Covered (V.Popup));
         Menus.Handle_Pointer (V.Popup, V.Menu, E.Action, E.X, E.Y, Chosen, Handled);
         Add_Damage (V.Damage, Menus.Covered (V.Popup));
         Menu_Chosen (V, Chosen);
         if Handled then
            return;
         end if;
      elsif Menus.Is_Open (V.Popup) and then E.Action = Controls.Pointer_Press then
         Add_Damage (V.Damage, Menus.Covered (V.Popup));
         Menus.Close (V.Popup);
      end if;

      --  Hover: tooltips and the faces under the pointer.
      if E.Action = Controls.Pointer_Move then
         Tooltips.Pointer_At (V.Tip, V.Tips, Map, E.X, E.Y, Now_Ms, Tip_Damage);
         Add_Damage (V.Damage, Tip_Damage);
         if Point_In_Rect (E.X, E.Y, V.Tab_Row) or else Point_In_Rect (V.Pointer_X, V.Pointer_Y, V.Tab_Row) then
            Add_Damage (V.Damage, V.Tab_Row);
         end if;
      else
         Tooltips.Dismiss (V.Tip, Tip_Damage);
         Add_Damage (V.Damage, Tip_Damage);
      end if;
      V.Pointer_X := E.X;
      V.Pointer_Y := E.Y;

      --  The page: what happens over it, or since a press on it.
      if (In_Content and then not (E.Action = Controls.Pointer_Release and then not V.Page_Captured))
        or else V.Page_Captured
      then
         case E.Action is
            when Controls.Pointer_Press =>
               if E.Time_Ms - V.Last_Click_Ms <= DOUBLE_CLICK_MS
                 and then abs (Integer (E.X) - Integer (V.Click_X)) <= DOUBLE_CLICK_DISTANCE
                 and then abs (Integer (E.Y) - Integer (V.Click_Y)) <= DOUBLE_CLICK_DISTANCE
               then
                  V.Clicks := V.Clicks + 1;
               else
                  V.Clicks := 1;
               end if;
               V.Last_Click_Ms := E.Time_Ms;
               V.Click_X := E.X;
               V.Click_Y := E.Y;
               V.Page_Buttons := V.Page_Buttons or Button_Bit (E.Button);
               V.Page_Captured := True;
               Focus_Page (V);
               Page_Pointer (V, E, BC.Pointer_Down, Button_Bit (E.Button));
            when Controls.Pointer_Release =>
               V.Page_Buttons := V.Page_Buttons and not Button_Bit (E.Button);
               V.Page_Captured := V.Page_Buttons /= 0;
               Page_Pointer (V, E, BC.Pointer_Up, Button_Bit (E.Button));
            when Controls.Pointer_Move =>
               Page_Pointer (V, E, BC.Pointer_Move, 0);
            when Controls.Pointer_Cancel =>
               V.Page_Buttons := 0;
               V.Page_Captured := False;
               Page_Pointer (V, E, BC.Pointer_Leave, 0);
         end case;
         return;
      end if;

      --  The tab strip: a press shows a tab or presses its close box; the
      --  middle button closes the tab under it; a release on the pressed
      --  close box or the new-tab button acts.
      if Point_In_Rect (E.X, E.Y, V.Tab_Row) then
         declare
            K : constant Tab_Count := Tab_At (V, E.X, E.Y);
         begin
            if E.Action = Controls.Pointer_Press then
               if E.Button = Middle and then K /= 0 then
                  Close_Tab (V, K);
               elsif E.Button = Primary then
                  if K /= 0 and then Point_In_Rect (E.X, E.Y, Close_Box (V, K)) then
                     V.Pressed_Close := K;
                  elsif K /= 0 then
                     Show_Tab (V, K);
                  elsif Point_In_Rect (E.X, E.Y, New_Tab_Box (V)) then
                     V.Pressed_New := True;
                  end if;
               end if;
               Add_Damage (V.Damage, V.Tab_Row);
            elsif E.Action = Controls.Pointer_Release and then E.Button = Primary then
               if V.Pressed_Close /= 0 and then K = V.Pressed_Close
                 and then Point_In_Rect (E.X, E.Y, Close_Box (V, K))
               then
                  Close_Tab (V, K);
               elsif V.Pressed_New and then Point_In_Rect (E.X, E.Y, New_Tab_Box (V)) then
                  Run (V, Cmd.New_Tab);
               end if;
               V.Pressed_Close := 0;
               V.Pressed_New := False;
               Add_Damage (V.Damage, V.Tab_Row);
            end if;
         end;
         return;
      end if;
      if E.Action = Controls.Pointer_Release then
         V.Pressed_Close := 0;
         V.Pressed_New := False;
      end if;

      --  The location field.
      if E.Action = Controls.Pointer_Press and then E.Button = Primary
        and then Point_In_Rect (E.X, E.Y, V.Field_Box)
      then
         if not V.Field_Focused then
            Focus_Location (V);
         end if;
         return;
      end if;

      --  The toolbar's buttons (dispatched by the platform as retained).
      Bars.Take_Chosen (V.Nav_Bar, Map, V.Keymap, Found, Item);
      if not Found then
         Bars.Take_Chosen (V.Page_Bar, Map, V.Keymap, Found, Item);
      end if;
      if Found and then Cmd.Enabled (Item) then
         Run (V, Item);
         Add_Damage (V.Damage, V.Tool_Row);
      end if;
   end Handle_Pointer;

   procedure Handle (State : in out View_State; Item : Event; Map : in out Controls.Control_Map) is
      V : View_Record renames State.Data.all;
      Tip_Damage : Rect;
   begin
      case Item.Kind is
         when Key_Event =>
            Handle_Key (V, Item);
         when Key_Release =>
            if Bar_Menus.Cues_Shown (V.Menu_Bar_State) /= (Item.Alt or else Bar_Menus.Is_Open (V.Menu_Bar_State))
            then
               Add_Damage (V.Damage, Menu_Cover (V));
            end if;
            Bar_Menus.Set_Alt_Held (V.Menu_Bar_State, Item.Alt);
            Reveal.Key_Event
              (V.Modifiers, Item.Key, False,
               [Keys.Shift => Item.Shift, Keys.Ctrl => Item.Control, Keys.Alt => Item.Alt, others => False],
               Now_Ms);
            if not V.Field_Focused then
               Flush_Pending (V);
               Send_Key (V, Item, Down => False, Code_Point => 0);
            end if;
         when Text_Event =>
            Handle_Text (V, Item);
         when Pointer_Event =>
            Flush_Pending (V);
            Handle_Pointer (V, Item, Map);
         when Wheel =>
            Flush_Pending (V);
            Tooltips.Dismiss (V.Tip, Tip_Damage);
            Add_Damage (V.Damage, Tip_Damage);
            if Dialogs.Is_Open (V.Dialog) then
               null;
            elsif Point_In_Rect (Item.X, Item.Y, V.Content) and then not Menus.Is_Open (V.Popup) then
               Page_Pointer (V, Item, BC.Pointer_Wheel, 0);
            elsif Point_In_Rect (Item.X, Item.Y, V.Tab_Row) and then V.Count > 1 then
               --  The wheel over the tabs moves between them.
               Run (V, (if Item.Steps > 0 then Cmd.Previous_Tab else Cmd.Next_Tab));
            end if;
         when Resize =>
            V.Damage := (0, 0, Natural'Max (Item.X, 1), Natural'Max (Item.Y, 1));
      end case;
   end Handle;

   procedure Pump (State : in out View_State) is
      V : View_Record renames State.Data.all;
      N : BC.Notice;
   begin
      while BC.Next_Notice (N) /= 0 loop
         declare
            K : constant Tab_Count := Find (V, N.Tab);
         begin
            case N.Kind is
               when BC.Notice_State =>
                  if K /= 0 then
                     Refresh (V, K);
                     if K = V.Current then
                        Damage_Chrome (V);
                     else
                        Add_Damage (V.Damage, V.Tab_Row);
                     end if;
                  end if;
               when BC.Notice_Frame | BC.Notice_None =>
                  null;
               when BC.Notice_Open_Tab =>
                  Open_Tab (V, BC.Text_Of (N.Text, N.Text_Bytes), (N.Flags and BC.OPEN_ACTIVATE) /= 0);
               when BC.Notice_Adopt_Tab =>
                  Add_Tab (V, N.Tab, (N.Flags and BC.OPEN_ACTIVATE) /= 0);
               when BC.Notice_Close_Tab =>
                  if K /= 0 then
                     Close_Tab (V, K);
                  end if;
               when BC.Notice_Activate_Tab =>
                  if K /= 0 then
                     Show_Tab (V, K);
                  end if;
               when BC.Notice_Context_Menu =>
                  if K /= 0 and then K = V.Current then
                     Open_Context_Menu (V, N);
                  end if;
               when BC.Notice_Clipboard_Write =>
                  if V.Settings.Write_Clipboard /= null then
                     V.Settings.Write_Clipboard (BC.Text_Of (N.Text, N.Text_Bytes));
                  end if;
               when BC.Notice_Clipboard_Read =>
                  declare
                     Text : String (1 .. BC.NOTICE_TEXT_CAPACITY);
                     Last : Natural := 0;
                  begin
                     if V.Settings.Read_Clipboard /= null then
                        V.Settings.Read_Clipboard (Text, Last);
                     end if;
                     BC.Answer_Clipboard (N.Request, C_Of (Text (1 .. Last)), Unsigned_32 (Last));
                  end;
               when BC.Notice_Unhandled_Key =>
                  --  The page left it alone: a Page_First command may run.
                  declare
                     Code : constant Keys.Set1_Code := Keys.Set1_Code (N.Scancode and 16#7F#);
                     Is_Nav : constant Boolean :=
                       N.Scancode in 16#47# .. 16#49# | 16#4B# | 16#4D# | 16#4F# .. 16#53#;
                     Chord : constant Keys.Chord :=
                       (Modifiers => Keys.Modifiers_Of (Unsigned_64 (N.Modifiers)),
                        Pressed   => Keys.From_Set1 (Code, Extended => Is_Nav));
                     Found : Boolean;
                     Item : Cmd.Command;
                  begin
                     Cmd.Map.Find (V.Keymap, Chord, Found, Item);
                     if Found and then Cmd.Page_First (Item) and then Cmd.Enabled (Item) and then K = V.Current then
                        Run (V, Item);
                     end if;
                  end;
               when BC.Notice_Dialog =>
                  --  The page waits for the answer (CuBit.UI.Message_Dialogs).
                  Open_Dialog (V, N);
               when BC.Notice_Hub_Gone =>
                  Set_Message (V, "The browser's Hub ended");
                  V.Quit := True;
            end case;
         end;
      end loop;
      --  The page's own damage, for this frame's repaint and present.
      if V.Current /= 0 and then V.Content_W > 0 and then V.Content_H > 0 then
         declare
            R : BC.Region;
         begin
            if BC.Frame_Damage (Active_Id (V), Integer_32 (V.Content_W), Integer_32 (V.Content_H), R) /= 0 then
               Add_Damage (V.Damage, Logical_Damage (V, R));
            end if;
         end;
      end if;
      --  The loading strip moves while loading, and is cleared once.
      if V.Current /= 0 and then (V.Tabs (V.Current).Loading or else V.Was_Loading) then
         Add_Damage (V.Damage, V.Busy_Box);
      end if;
      if V.Message_Length > 0 and then BC.Now_Us >= V.Message_Until then
         V.Message_Length := 0;
         Add_Damage (V.Damage, V.Status_Box);
      end if;
      if V.Show_Latency then
         Add_Damage (V.Damage, V.Status_Box);
      end if;
   end Pump;

   --  What a tab shows: its title, else its address (UTF-8; the toolkit
   --  draws it).
   function Tab_Label (T : Tab_Entry) return String is
     ((if T.Crashed then "Crashed: " else "")
      & (if T.Title_Length > 0 then T.Title (1 .. T.Title_Length)
         elsif T.URL_Length > 0 then T.URL (1 .. T.URL_Length)
         else "New Tab"));

   procedure Draw_Tabs (V : in out View_Record; C : Canvas; UI : CuBit.UI.State.UI_State; Colors : Theme) is
      Hot_X : constant Natural := UI.pointer.x;
      Hot_Y : constant Natural := UI.pointer.y;
   begin
      Strips.Draw_Strip (C, V.Tab_Row, Colors);
      for K in 1 .. V.Count loop
         if Strips.Shown (V.Tab_Row, V.Count, K) then
            declare
               T : Tab_Entry renames V.Tabs (K);
               Box : constant Rect := Tab_Box (V, K);
               Close : constant Rect := Close_Box (V, K);
               Hot : constant Boolean := UI.pointer.enabled and then Point_In_Rect (Hot_X, Hot_Y, Box);
               Label : constant String := Tab_Label (T);
            begin
               Strips.Draw_Tab
                 (C, V.Tab_Row, V.Count, K, Colors, Label, K = V.Current, Hot,
                  (if V.Pressed_Close = K then Strips.Close_Pressed
                   elsif Hot and then Point_In_Rect (Hot_X, Hot_Y, Close) then Strips.Close_Hot
                   elsif Hot or else K = V.Current then Strips.Close_Shown
                   else Strips.Close_Hidden));
               Tooltips.Set_Region (V.Tips, Close, Cmd.Description (Cmd.Close_Tab),
                                    Cmd.Map.Hint (V.Keymap, Cmd.Close_Tab));
               Tooltips.Set_Region (V.Tips, Box, Label);
            end;
         end if;
      end loop;
      declare
         Box : constant Rect := New_Tab_Box (V);
      begin
         Strips.Draw_New_Tab
           (C, V.Tab_Row, V.Count, Colors, V.Count < MAXIMUM_TABS,
            UI.pointer.enabled and then Point_In_Rect (Hot_X, Hot_Y, Box), V.Pressed_New);
         Tooltips.Set_Region (V.Tips, Box, Cmd.Description (Cmd.New_Tab), Cmd.Map.Hint (V.Keymap, Cmd.New_Tab));
      end;
   end Draw_Tabs;

   function Status_Text (V : View_Record) return String is
      T : constant Tab_Entry := (if V.Current = 0 then (others => <>) else V.Tabs (V.Current));
   begin
      if V.Message_Length > 0 then
         return V.Message (1 .. V.Message_Length);
      elsif T.Hover_Length > 0 then
         return T.Hover (1 .. T.Hover_Length);
      elsif T.Loading then
         return "Loading " & T.URL (1 .. T.URL_Length);
      end if;
      return "";
   end Status_Text;

   function Latency_Text return String is
      Report : BC.Latency_Report;
      function Ms (Us : Unsigned_64) return String is
         Tenths : constant Unsigned_64 := (Us + 50) / 100;
         Whole : constant String := Unsigned_64'Image (Tenths / 10);
         Part : constant String := Unsigned_64'Image (Tenths mod 10);
      begin
         return Whole (Whole'First + 1 .. Whole'Last) & "." & Part (Part'First + 1 .. Part'Last);
      end Ms;
   begin
      BC.Latency (Report);
      declare
         S : constant BC.Stage_Stats := Report.Stages (BC.Input_To_Present);
      begin
         return "input to present p50 " & Ms (S.P50_Us) & " p99 " & Ms (S.P99_Us) & " ms (n="
           & Unsigned_64'Image (S.Count) & ")";
      end;
   end Latency_Text;

   procedure Render
     (State : in out View_State; C : Canvas; Bounds : Rect; UI : in out CuBit.UI.State.UI_State;
      Map : in out Controls.Control_Map)
   is
      V : View_Record renames State.Data.all;
      Colors : constant Theme := Current_Theme;
      Clip : constant Rect := (if C.clipEnabled then C.clip else Bounds);
      Time : constant Unsigned_64 := Now_Ms;
      T : constant Tab_Entry := (if V.Current = 0 then (others => <>) else V.Tabs (V.Current));
   begin
      --  The canvas's density is the page's device pixel ratio.
      if C.densityNumerator /= V.Scale_N or else C.densityDenominator /= V.Scale_D then
         V.Scale_N := C.densityNumerator;
         V.Scale_D := C.densityDenominator;
         BC.Set_Device_Pixel_Ratio (double (V.Scale_N) / double (V.Scale_D));
         V.Damage := Bounds;
      end if;
      Layout (V, Bounds);
      CuBit.UI.State.Begin_Frame (UI);
      Controls.Clear (Map);
      Tooltips.Clear (V.Tips);
      Cmd.Live := (Can_Go_Back => T.Can_Go_Back, Can_Go_Forward => T.Can_Go_Forward, Loading => T.Loading,
                   Bookmarked => T.Bookmarked, Tabs => V.Count);
      V.Shown_Reveal := Reveal.Revealed (V.Modifiers, Time);
      --  Reload while idle, Stop while loading: the button runs, shows and
      --  hints (Esc) the command it is.
      if T.Loading /= V.Showing_Stop then
         V.Showing_Stop := T.Loading;
         Bars.Replace_Command (V.Nav_Bar, RELOAD_BUTTON, (if T.Loading then Cmd.Stop else Cmd.Reload));
      end if;
      V.Menu_Bar := Build_Menu_Bar (V);

      --  The tab strip.
      Controls.Add_Surface (Map, TAB_STRIP_ID, V.Tab_Row);
      if Overlaps (V.Tab_Row, Clip) then
         Draw_Tabs (V, C, UI, Colors);
      end if;

      --  The toolbar: back, forward, reload (stop while loading), the
      --  location field, then bookmark, bookmarks and history.
      if Overlaps (V.Tool_Row, Clip) then
         CuBit.UI.Widgets.Toolbar (C, V.Tool_Row, Colors);
      end if;
      Bars.Draw (C, Map, V.Tips, V.Nav_Bar, V.Keymap, V.Nav_Area, Colors, UI.pointer, V.Shown_Reveal, Time);
      Bars.Draw (C, Map, V.Tips, V.Page_Bar, V.Keymap, V.Page_Area, Colors, UI.pointer, V.Shown_Reveal, Time);
      Controls.Add (Map, LOCATION_ID, V.Field_Box, V.Tool_Row, Pointer_Text);
      Tooltips.Set (V.Tips, LOCATION_ID, Cmd.Description (Cmd.Open_Location),
                    Cmd.Map.Hint (V.Keymap, Cmd.Open_Location));
      if Overlaps (V.Field_Box, Clip) then
         if V.Field_Focused then
            Draw_Text_Edit_Field
              (C, V.Field_Box, Colors, Ed.Content (V.Field), Ed.Cursor (V.Field) - 1,
               Ed.Selection_First (V.Field) - 1, Ed.Selection_Last (V.Field) - 1, True, False);
         else
            Draw_Text_Edit_Field
              (C, V.Field_Box, Colors, Fit_UI_Text (T.URL (1 .. T.URL_Length), V.Field_Box.w),
               0, 0, 0, False,
               UI.pointer.enabled and then Point_In_Rect (UI.pointer.x, UI.pointer.y, V.Field_Box),
               suggestion => (if T.URL_Length = 0 then "Search or type an address" else ""));
         end if;
      end if;

      --  The loading strip.
      if Overlaps (V.Busy_Box, Clip) then
         if T.Loading then
            CuBit.UI.Busy_Bars.Draw (C, V.Busy_Box, Colors, Time);
         else
            Fill_Rect (C, V.Busy_Box, Colors.panel);
         end if;
      end if;
      V.Was_Loading := T.Loading;

      --  The page: its frame, copied where this repaint covers it.
      Controls.Add_Surface
        (Map, CONTENT_ID, V.Content,
         (case T.Cursor is
            when BC.Cursor_Text => Pointer_Text,
            when BC.Cursor_Resize_Horizontal => Pointer_Resize_Horizontal,
            when BC.Cursor_Resize_Vertical => Pointer_Resize_Vertical,
            when BC.Cursor_Resize_Diagonal => Pointer_Resize_Diagonal,
            when others => Pointer_Default));
      declare
         Repair : constant Rect := Intersect (Clip, V.Content);
      begin
         V.Copied := False;
         if not Is_Empty (Repair) then
            if V.Current = 0 then
               Fill_Rect (C, Repair, Colors.desktop);
            else
               --  Device pixels: the canvas's storage is at its density.
               declare
                  Left : constant Natural := Geometry.Edge (V.Content.x, V.Scale_N, V.Scale_D);
                  Top : constant Natural := Geometry.Edge (V.Content.y, V.Scale_N, V.Scale_D);
                  From_X : constant Natural := Geometry.Edge (Repair.x, V.Scale_N, V.Scale_D);
                  From_Y : constant Natural := Geometry.Edge (Repair.y, V.Scale_N, V.Scale_D);
               begin
                  V.Copied := BC.Copy_Frame
                    (Active_Id (V), C.addr + Storage_Offset (Top * C.pitch + Left * BYTES_PER_PIXEL),
                     Integer_32 (C.pitch), Integer_32 (V.Content_W), Integer_32 (V.Content_H),
                     (X => Integer_32 (From_X - Left), Y => Integer_32 (From_Y - Top),
                      W => Integer_32 (Geometry.Edge (Repair.x + Repair.w, V.Scale_N, V.Scale_D) - From_X),
                      H => Integer_32 (Geometry.Edge (Repair.y + Repair.h, V.Scale_N, V.Scale_D) - From_Y))) /= 0;
               end;
            end if;
         end if;
      end;

      --  The status line: what the pointer is over, or the page's state,
      --  and the shortcuts that matter most.
      if Overlaps (V.Status_Box, Clip) then
         declare
            Hints : CuBit.UI.Status_Lines.Line;
         begin
            CuBit.UI.Status_Lines.Clear (Hints);
            for Hinted of Status_Hints loop
               declare
                  Item : constant Cmd.Command := (if Hinted = Cmd.Reload and then T.Loading then Cmd.Stop else Hinted);
               begin
                  CuBit.UI.Status_Lines.Add_Hint (Hints, Cmd.Map.Hint (V.Keymap, Item), Cmd.Caption (Item));
               end;
            end loop;
            CuBit.UI.Status_Lines.Draw
              (C, V.Status_Box, Colors, Status_Text (V), Hints, (if V.Show_Latency then Latency_Text else ""));
         end;
      end if;

      --  Over everything: the menu bar and its open menu, the context menu,
      --  a tooltip, held modifiers' keys.
      --  Its controls and popup are laid out in the whole window, whatever
      --  this repaint's clip (as Text and Calculator do).
      declare
         Whole : Canvas := C;
      begin
         Whole.inputClipEnabled := True;
         Whole.inputClip := Bounds;
         Bar_Menus.Draw (Whole, Map, V.Menu_Bar_State, V.Menu_Bar, MENU_BASE, V.Menu_Row, Colors,
                         Menu_Popup_Width (V), MENU_ROW_HEIGHT);
      end;
      Menus.Draw (C, Map, V.Popup, V.Menu, Colors, POPUP_BASE);
      Dialogs.Draw (C, V.Dialog, Bounds, Colors, UI.pointer.x, UI.pointer.y);
      if not Menus.Is_Open (V.Popup) and then not Dialogs.Is_Open (V.Dialog)
        and then not Bar_Menus.Is_Open (V.Menu_Bar_State)
      then
         Tooltips.Draw (C, V.Tip, V.Tips, Bounds, Colors);
      end if;
      Bars.Draw_Reveal (C, V.Nav_Bar, V.Keymap, Colors, V.Shown_Reveal, Bounds);
      Bars.Draw_Reveal (C, V.Page_Bar, V.Keymap, Colors, V.Shown_Reveal, Bounds);
      CuBit.UI.State.Finish_Frame (UI);
   end Render;

   procedure Take_Damage (State : in out View_State; Area : out Rect) is
      V : View_Record renames State.Data.all;
   begin
      Area := Intersect (V.Damage, V.Bounds);
      V.Damage := (others => 0);
   end Take_Damage;

   procedure Note_Damage (State : in out View_State; Area : Rect) is
   begin
      Add_Damage (State.Data.Damage, Area);
   end Note_Damage;

   procedure Presented (State : in out View_State; Now_Us : Unsigned_64) is
      V : View_Record renames State.Data.all;
   begin
      if V.Copied and then V.Current /= 0 then
         BC.Presented (Active_Id (V), Now_Us);
         V.Copied := False;
      end if;
   end Presented;

   function Next_Deadline_Us (State : View_State) return Unsigned_64 is
      V : View_Record renames State.Data.all;
      Time : constant Unsigned_64 := Now_Ms;
      Due_Ms : Unsigned_64 := Unsigned_64'Last;
      procedure Earliest (Ms : Unsigned_64) is
      begin
         Due_Ms := Unsigned_64'Min (Due_Ms, Ms);
      end Earliest;
   begin
      if V.Current /= 0 and then V.Tabs (V.Current).Loading then
         Earliest (CuBit.UI.Busy_Bars.Next_Frame (Time));
      end if;
      Earliest (Tooltips.Next_Deadline (V.Tip));
      Earliest (Reveal.Next_Deadline (V.Modifiers, Time));
      Earliest (Bars.Next_Deadline (V.Nav_Bar));
      Earliest (Bars.Next_Deadline (V.Page_Bar));
      if V.Message_Length > 0 then
         Earliest (V.Message_Until / MICROSECONDS_PER_MILLISECOND);
      end if;
      return (if Due_Ms = Unsigned_64'Last or else Due_Ms > Unsigned_64'Last / MICROSECONDS_PER_MILLISECOND
              then Unsigned_64'Last else Due_Ms * MICROSECONDS_PER_MILLISECOND);
   end Next_Deadline_Us;

   function Quit_Requested (State : View_State) return Boolean is (State.Data.Quit);
   function Tabs (State : View_State) return Tab_Count is (State.Data.Count);
   function Active (State : View_State) return Tab_Count is (State.Data.Current);
   function Active_Tab (State : View_State) return Browser_Core.Tab_ID is (Active_Id (State.Data.all));
   function Label (State : View_State; K : Tab_Index) return String is (Tab_Label (State.Data.Tabs (K)));
   function Title (State : View_State; K : Tab_Index) return String is
     (State.Data.Tabs (K).Title (1 .. State.Data.Tabs (K).Title_Length));
   --  " — " in UTF-8 (U+2014 between spaces).
   TITLE_SEPARATOR : constant String :=
     " " & Character'Val (16#E2#) & Character'Val (16#80#) & Character'Val (16#94#) & " ";

   function Window_Title (State : View_State) return String is
     (if State.Data.Current = 0 or else State.Data.Tabs (State.Data.Current).Title_Length = 0
      then APPLICATION_NAME
      else State.Data.Tabs (State.Data.Current).Title (1 .. State.Data.Tabs (State.Data.Current).Title_Length)
           & TITLE_SEPARATOR & APPLICATION_NAME);

   function Location (State : View_State) return String is
     (if State.Data.Current = 0 then ""
      else State.Data.Tabs (State.Data.Current).URL (1 .. State.Data.Tabs (State.Data.Current).URL_Length));
   function Location_Text (State : View_State) return String is (Ed.Content (State.Data.Field));
   function Page_Copied (State : View_State) return Boolean is (State.Data.Copied and then State.Data.Current /= 0);
   function Loading (State : View_State) return Boolean is
     (State.Data.Current /= 0 and then State.Data.Tabs (State.Data.Current).Loading);
   function Frames (State : View_State) return Unsigned_32 is
     (if State.Data.Current = 0 then 0 else State.Data.Tabs (State.Data.Current).Frames);
   function Location_Focused (State : View_State) return Boolean is (State.Data.Field_Focused);
   function Menu_Open (State : View_State) return Boolean is (Menus.Is_Open (State.Data.Popup));
   function Dialog_Open (State : View_State) return Boolean is (Dialogs.Is_Open (State.Data.Dialog));
   function Page_Width (State : View_State) return Natural is (State.Data.Content_W);
   function Page_Height (State : View_State) return Natural is (State.Data.Content_H);
   function Bookmarked (State : View_State) return Boolean is
     (State.Data.Current /= 0 and then State.Data.Tabs (State.Data.Current).Bookmarked);
   function Dialog_Title (State : View_State) return String is (Dialogs.Title (State.Data.Dialog));
   function Content_Area (State : View_State) return Rect is (State.Data.Content);
   function New_Tab_Area (State : View_State) return Rect is (New_Tab_Box (State.Data.all));
   function Menu_Bar_Open (State : View_State) return Boolean is (Bar_Menus.Is_Open (State.Data.Menu_Bar_State));
   function Menu_Popup_Area (State : View_State) return Rect is
     (Bar_Menus.Popup_Bounds (State.Data.Menu_Bar_State, State.Data.Menu_Bar, State.Data.Menu_Row, State.Data.Bounds,
                              Menu_Popup_Width (State.Data.all), MENU_ROW_HEIGHT));
   function Hovered_Link (State : View_State) return String is
     (if State.Data.Current = 0 then ""
      else State.Data.Tabs (State.Data.Current).Hover (1 .. State.Data.Tabs (State.Data.Current).Hover_Length));
end Browser_View;
