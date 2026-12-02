------------------------------------------------------------------------------
--  CuBit browser
--  Copyright (C) 2026 Jon Andrew
--  SPDX-License-Identifier: GPL-3.0-or-later
--
--  @summary
--  The browser window's commands and their keymap (CuBit.UI.Keymaps,
--  UI-052): one table of default chords, the one source of dispatch and of
--  every keycap the window shows (toolbar tooltips, the context menu, the
--  status line's hints, the modifier reveal).
--
--  @description
--  Most commands are the window's before the page's: Ctrl+T opens a tab
--  whatever the page does with it. Page_First ones go to the page first
--  and run only when the page leaves the key alone (Escape stops loading,
--  unless the page closes a dialog of its own with it).
------------------------------------------------------------------------------
with CuBit.UI.Icons;
with CuBit.UI.Keycaps;
with CuBit.UI.Keymaps;
with CuBit.Keys;

package Browser_Commands is
   type Command is
     (Go_Back, Go_Forward, Reload, Stop, Open_Location, New_Tab, Close_Tab, Next_Tab, Previous_Tab,
      Zoom_In, Zoom_Out, Zoom_Reset, Show_Latency, Quit, Undo, Redo,
      Bookmark_Page, Show_Bookmarks, Show_History,
      --  The context menu's own (no chord of their own).
      Open_Link_In_New_Tab, Copy_Link, Copy_Selection, Cut_Selection, Paste, Select_All);

   --  The toolkit's standard editing chords (CuBit.UI.Standard_Keys: no app
   --  binds them), which act on the page while it has the focus, as its
   --  Edit commands: Copy, Cut, Paste, Select All. Found False for others.
   procedure Find_Standard (Item : CuBit.Keys.Chord; Found : out Boolean; Target : out Command);

   package Map is new CuBit.UI.Keymaps (Command);

   --  The defaults: every command's chords, the first one its hint, and
   --  the menu titles' mnemonics reserved (Refused counts any that clash).
   procedure Load_Defaults (Keymap : out Map.Keymap; Refused : out Natural);

   --  The menu bar's menus, in order, and each one's title and mnemonic
   --  (Alt + that letter opens it; Load_Defaults reserves the chords).
   type Menu_Name is (File_Menu, Edit_Menu, View_Menu, History_Menu, Bookmarks_Menu);
   function Menu_Title (Item : Menu_Name) return String;
   function Menu_Mnemonic (Item : Menu_Name) return CuBit.Keys.Key;
   --  What each menu lists, in order (a separator before Separated ones).
   type Menu_Entry is record
      Menu : Menu_Name;
      Item : Command;
      Separated : Boolean;
   end record;
   type Menu_Entries is array (Positive range <>) of Menu_Entry;
   MENU_LAYOUT : constant Menu_Entries :=
     [(File_Menu, New_Tab, False), (File_Menu, Close_Tab, False), (File_Menu, Open_Location, False),
      (File_Menu, Quit, True),
      (Edit_Menu, Undo, False), (Edit_Menu, Redo, False), (Edit_Menu, Cut_Selection, True),
      (Edit_Menu, Copy_Selection, False), (Edit_Menu, Paste, False), (Edit_Menu, Select_All, False),
      (View_Menu, Reload, False), (View_Menu, Stop, False), (View_Menu, Zoom_In, True),
      (View_Menu, Zoom_Out, False), (View_Menu, Zoom_Reset, False), (View_Menu, Next_Tab, True),
      (View_Menu, Previous_Tab, False), (View_Menu, Show_Latency, True),
      (History_Menu, Go_Back, False), (History_Menu, Go_Forward, False), (History_Menu, Show_History, True),
      (Bookmarks_Menu, Bookmark_Page, False), (Bookmarks_Menu, Show_Bookmarks, False)];
   --  A command's mnemonic in its menu (a letter of its caption).
   function Mnemonic (Item : Command) return Character;

   --  Runs only when the page did not take the key.
   function Page_First (Item : Command) return Boolean is (Item = Stop);

   --  The standard chord a context-menu command shows (the toolkit's
   --  clipboard chords, which no app binds), or No_Chord.
   function Standard_Hint (Item : Command) return CuBit.Keys.Chord;

   function Caption (Item : Command) return String;
   function Description (Item : Command) return String;
   function Picture (Item : Command) return CuBit.UI.Icons.Icon;
   --  Every command's cap is neutral: none destroys anything.
   function Shade (Item : Command) return CuBit.UI.Keycaps.Tone;

   --  What the toolbar's buttons read of the tab on display: the view
   --  sets it before drawing them (Button_Bars asks without an argument).
   type Live_State is record
      Can_Go_Back, Can_Go_Forward, Loading, Bookmarked : Boolean := False;
      Tabs : Natural := 0;
   end record;
   Live : Live_State;
   function Enabled (Item : Command) return Boolean;
   --  Bookmark_Page is a toggle: checked while the page is bookmarked.
   function Checked (Item : Command) return Boolean;
end Browser_Commands;
