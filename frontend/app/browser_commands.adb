------------------------------------------------------------------------------
--  CuBit browser
--  Copyright (C) 2026 Jon Andrew
--  SPDX-License-Identifier: GPL-3.0-or-later
------------------------------------------------------------------------------
with CuBit.UI.Standard_Keys;

package body Browser_Commands is
   package Keys renames CuBit.Keys;
   use type Keys.Key, Keys.Chord, Keys.Modifier, Keys.Modifier_Set, Map.Bind_Result;

   procedure Load_Defaults (Keymap : out Map.Keymap; Refused : out Natural) is
      Defaults : constant Map.Binding_List :=
        [(Keys.Alt + Keys.Left, Go_Back),
         (Keys.Alt + Keys.Right, Go_Forward),
         (+Keys.F5, Reload),
         (Keys.Ctrl + Keys.R, Reload),
         (+Keys.Escape, Stop),
         (Keys.Ctrl + Keys.L, Open_Location),
         (+Keys.F6, Open_Location),
         (Keys.Ctrl + Keys.T, New_Tab),
         (Keys.Ctrl + Keys.W, Close_Tab),
         (Keys.Ctrl + Keys.Tab, Next_Tab),
         (Keys.Ctrl + Keys.Page_Down, Next_Tab),
         (Keys.Ctrl + Keys.Shift + Keys.Tab, Previous_Tab),
         (Keys.Ctrl + Keys.Page_Up, Previous_Tab),
         (Keys.Ctrl + Keys.Equals, Zoom_In),
         (Keys.Ctrl + Keys.Minus, Zoom_Out),
         (Keys.Ctrl + Keys.Digit_0, Zoom_Reset),
         (+Keys.F12, Show_Latency),
         (Keys.Ctrl + Keys.Q, Quit),
         (Keys.Ctrl + Keys.Z, Undo),
         (Keys.Ctrl + Keys.Shift + Keys.Z, Redo),
         (Keys.Ctrl + Keys.Y, Redo),
         (Keys.Ctrl + Keys.D, Bookmark_Page),
         (Keys.Ctrl + Keys.Shift + Keys.O, Show_Bookmarks),
         (Keys.Ctrl + Keys.H, Show_History)];
      procedure Reserve is new CuBit.UI.Standard_Keys.Reserve_Clipboard (Map);
      Clipboard_Refused : Natural;
   begin
      Map.Load (Keymap, Defaults, Refused);
      Reserve (Keymap, Clipboard_Refused);
      Refused := Refused + Clipboard_Refused;
      for Item in Menu_Name loop
         declare
            Result : Map.Bind_Result;
         begin
            Map.Reserve_Mnemonic (Keymap, Menu_Mnemonic (Item), Result);
            if Result /= Map.Bound then
               Refused := Refused + 1;
            end if;
         end;
      end loop;
   end Load_Defaults;

   procedure Find_Standard (Item : Keys.Chord; Found : out Boolean; Target : out Command) is
      use CuBit.UI.Standard_Keys;
   begin
      Found := True;
      if Item = Copy or else Item = Copy_Insert then
         Target := Copy_Selection;
      elsif Item = Cut or else Item = Cut_Delete then
         Target := Cut_Selection;
      elsif Item = CuBit.UI.Standard_Keys.Paste or else Item = Paste_Insert then
         Target := Browser_Commands.Paste;
      elsif Item = Keys.Ctrl + Keys.A then
         Target := Select_All;
      else
         Found := False;
         Target := Command'First;
      end if;
   end Find_Standard;

   function Standard_Hint (Item : Command) return Keys.Chord is
     (case Item is
        when Copy_Selection => CuBit.UI.Standard_Keys.Copy,
        when Cut_Selection => CuBit.UI.Standard_Keys.Cut,
        when Paste => CuBit.UI.Standard_Keys.Paste,
        when Select_All => Keys.Ctrl + Keys.A,
        when others => Keys.No_Chord);

   function Menu_Title (Item : Menu_Name) return String is
     (case Item is
        when File_Menu => "File",
        when Edit_Menu => "Edit",
        when View_Menu => "View",
        when History_Menu => "History",
        when Bookmarks_Menu => "Bookmarks");

   function Menu_Mnemonic (Item : Menu_Name) return Keys.Key is
     (case Item is
        when File_Menu => Keys.F,
        when Edit_Menu => Keys.E,
        when View_Menu => Keys.V,
        when History_Menu => Keys.H,
        when Bookmarks_Menu => Keys.B);

   function Mnemonic (Item : Command) return Character is
     (case Item is
        when Go_Back => 'B',
        when Go_Forward => 'F',
        when Reload => 'R',
        when Stop => 'S',
        when New_Tab => 'T',
        when Close_Tab => 'C',
        when Next_Tab => 'N',
        when Previous_Tab => 'P',
        when Zoom_In => 'I',
        when Zoom_Out => 'O',
        when Zoom_Reset => 'A',
        when Show_Latency => 'L',
        when Quit => 'Q',
        when Undo => 'U',
        when Redo => 'R',
        when Bookmark_Page => 'B',
        when Show_Bookmarks => 'S',
        when Show_History => 'H',
        when Cut_Selection => 't',
        when Copy_Selection => 'C',
        when Paste => 'P',
        when Select_All => 'A',
        when Open_Location => 'L',
        when Open_Link_In_New_Tab | Copy_Link => ' ');

   function Caption (Item : Command) return String is
     (case Item is
        when Go_Back => "Back",
        when Go_Forward => "Forward",
        when Reload => "Reload",
        when Stop => "Stop",
        when Open_Location => "Location",
        when New_Tab => "New Tab",
        when Close_Tab => "Close Tab",
        when Next_Tab => "Next Tab",
        when Previous_Tab => "Previous Tab",
        when Zoom_In => "Zoom In",
        when Zoom_Out => "Zoom Out",
        when Zoom_Reset => "Actual Size",
        when Show_Latency => "Latency",
        when Quit => "Quit",
        when Undo => "Undo",
        when Redo => "Redo",
        when Bookmark_Page => "Bookmark",
        when Show_Bookmarks => "Bookmarks",
        when Show_History => "History",
        when Cut_Selection => "Cut",
        when Open_Link_In_New_Tab => "Open Link in New Tab",
        when Copy_Link => "Copy Link",
        when Copy_Selection => "Copy",
        when Paste => "Paste",
        when Select_All => "Select All");

   function Description (Item : Command) return String is
     (case Item is
        when Go_Back => "Go back one page",
        when Go_Forward => "Go forward one page",
        when Reload => "Load this page again",
        when Stop => "Stop loading this page",
        when Open_Location => "Type an address or a search",
        when New_Tab => "Open a new tab",
        when Close_Tab => "Close this tab",
        when Next_Tab => "Show the next tab",
        when Previous_Tab => "Show the previous tab",
        when Zoom_In => "Make the page larger",
        when Zoom_Out => "Make the page smaller",
        when Zoom_Reset => "Show the page at its own size",
        when Show_Latency => "Show input-to-present latency",
        when Quit => "Close the browser",
        when Undo => "Undo the last edit in the page",
        when Redo => "Redo the last edit undone",
        when Bookmark_Page => "Bookmark this page, or remove its bookmark",
        when Show_Bookmarks => "Show the bookmarks in a new tab",
        when Show_History => "Show the pages visited in a new tab",
        when Cut_Selection => "Cut the selected text",
        when Open_Link_In_New_Tab => "Open the link in a new tab",
        when Copy_Link => "Copy the link's address",
        when Copy_Selection => "Copy the selected text",
        when Paste => "Paste into the page",
        when Select_All => "Select the whole page");

   function Picture (Item : Command) return CuBit.UI.Icons.Icon is
     (case Item is
        when Go_Back => CuBit.UI.Icons.Go_Back,
        when Go_Forward => CuBit.UI.Icons.Go_Forward,
        when Reload => CuBit.UI.Icons.Refresh,
        when Stop => CuBit.UI.Icons.Stop,
        when Close_Tab => CuBit.UI.Icons.Close,
        when New_Tab | Open_Link_In_New_Tab => CuBit.UI.Icons.New_Tab,
        when Open_Location => CuBit.UI.Icons.Search,
        when Copy_Link | Copy_Selection => CuBit.UI.Icons.Copy,
        when Cut_Selection => CuBit.UI.Icons.Move,
        when Paste => CuBit.UI.Icons.Paste,
        when Bookmark_Page => CuBit.UI.Icons.Favorites,
        when Show_Bookmarks => CuBit.UI.Icons.Bookmarks,
        when Show_History => CuBit.UI.Icons.History,
        when others => CuBit.UI.Icons.File);

   function Enabled (Item : Command) return Boolean is
     (case Item is
        when Go_Back => Live.Can_Go_Back,
        when Go_Forward => Live.Can_Go_Forward,
        when Stop => Live.Loading,
        when Reload | Close_Tab | Zoom_In | Zoom_Out | Zoom_Reset | Open_Location | Bookmark_Page => Live.Tabs > 0,
        when Next_Tab | Previous_Tab => Live.Tabs > 1,
        when others => True);
   function Shade (Item : Command) return CuBit.UI.Keycaps.Tone is
      pragma Unreferenced (Item);
   begin
      return CuBit.UI.Keycaps.Neutral;
   end Shade;

   function Checked (Item : Command) return Boolean is (Item = Bookmark_Page and then Live.Bookmarked);
end Browser_Commands;
