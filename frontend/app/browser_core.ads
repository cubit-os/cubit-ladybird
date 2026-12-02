------------------------------------------------------------------------------
--  CuBit browser
--  Copyright (C) 2026 Jon Andrew
--  SPDX-License-Identifier: GPL-3.0-or-later
--
--  @summary
--  The browser core (frontend/core/cubit_browser.h): Ladybird's Hub as the
--  window sees it. A thin binding: records laid out as the C structs,
--  enumerations with their C values, and the functions imported as they
--  are. Every call is from the window's thread.
------------------------------------------------------------------------------
with Interfaces; use Interfaces;
with Interfaces.C; use Interfaces.C;
with System;

package Browser_Core is
   TITLE_CAPACITY : constant := 512;
   URL_CAPACITY : constant := 4_096;
   NOTICE_TEXT_CAPACITY : constant := 4_096;
   NOTICE_DETAIL_CAPACITY : constant := 1_024;

   subtype Tab_ID is Unsigned_64;
   NO_TAB : constant Tab_ID := 0;

   type Notice_Kind is
     (Notice_None, Notice_State, Notice_Frame, Notice_Open_Tab, Notice_Adopt_Tab, Notice_Close_Tab,
      Notice_Activate_Tab, Notice_Context_Menu, Notice_Clipboard_Write, Notice_Clipboard_Read,
      Notice_Unhandled_Key, Notice_Dialog, Notice_Hub_Gone)
   with Convention => C, Size => 32;
   for Notice_Kind use
     (Notice_None => 0, Notice_State => 1, Notice_Frame => 2, Notice_Open_Tab => 3, Notice_Adopt_Tab => 4,
      Notice_Close_Tab => 5, Notice_Activate_Tab => 6, Notice_Context_Menu => 7, Notice_Clipboard_Write => 8,
      Notice_Clipboard_Read => 9, Notice_Unhandled_Key => 10, Notice_Dialog => 11, Notice_Hub_Gone => 12);

   --  Notice flags (cb_open_flags, cb_context_flags; a dialog's kind).
   OPEN_ACTIVATE : constant Unsigned_32 := 1;
   CONTEXT_LINK : constant Unsigned_32 := 1;
   CONTEXT_IMAGE : constant Unsigned_32 := 2;
   CONTEXT_EDITABLE : constant Unsigned_32 := 4;
   CONTEXT_SELECTION : constant Unsigned_32 := 8;
   DIALOG_ALERT : constant Unsigned_32 := 0;
   DIALOG_CONFIRM : constant Unsigned_32 := 1;
   DIALOG_PROMPT : constant Unsigned_32 := 2;

   type Notice is record
      Kind : Notice_Kind := Notice_None;
      Flags : Unsigned_32 := 0;
      Tab : Tab_ID := NO_TAB;
      X, Y : Integer_32 := 0;
      Scancode : Unsigned_32 := 0;
      Modifiers : Unsigned_32 := 0;
      Request : Unsigned_64 := 0;
      Text_Bytes : Unsigned_32 := 0;
      Text_Truncated : Unsigned_32 := 0;
      Text : char_array (1 .. NOTICE_TEXT_CAPACITY) := [others => nul];
      Detail_Bytes : Unsigned_32 := 0;
      Detail_Truncated : Unsigned_32 := 0;
      Detail : char_array (1 .. NOTICE_DETAIL_CAPACITY) := [others => nul];
   end record with Convention => C;

   type Cursor_Kind is
     (Cursor_Default, Cursor_Text, Cursor_Link, Cursor_Hidden, Cursor_Resize_Horizontal,
      Cursor_Resize_Vertical, Cursor_Resize_Diagonal)
   with Convention => C, Size => 32;
   for Cursor_Kind use
     (Cursor_Default => 0, Cursor_Text => 1, Cursor_Link => 2, Cursor_Hidden => 3,
      Cursor_Resize_Horizontal => 4, Cursor_Resize_Vertical => 5, Cursor_Resize_Diagonal => 6);

   type Tab_State is record
      Tab : Tab_ID := NO_TAB;
      Loading, Can_Go_Back, Can_Go_Forward, Crashed : Unsigned_8 := 0;
      Cursor : Cursor_Kind := Cursor_Default;
      Background : Unsigned_32 := 0;
      Frames : Unsigned_32 := 0;
      Title_Bytes, URL_Bytes, Hover_Bytes : Unsigned_32 := 0;
      Title_Truncated, URL_Truncated, Hover_Truncated : Unsigned_8 := 0;
      Bookmarked : Unsigned_8 := 0;
      Title : char_array (1 .. TITLE_CAPACITY) := [others => nul];
      URL : char_array (1 .. URL_CAPACITY) := [others => nul];
      Hover : char_array (1 .. URL_CAPACITY) := [others => nul];
   end record with Convention => C;

   --  CB_MOD_*: the toolkit's KEYMOD_* bits, and Super.
   MOD_SHIFT : constant Unsigned_32 := 1;
   MOD_CTRL : constant Unsigned_32 := 2;
   MOD_ALT : constant Unsigned_32 := 4;

   type Key_Action is (Key_Down, Key_Up) with Convention => C, Size => 32;
   for Key_Action use (Key_Down => 0, Key_Up => 1);

   type Key_Input is record
      Action : Key_Action := Key_Down;
      Scancode : Unsigned_32 := 0;
      Modifiers : Unsigned_32 := 0;
      Code_Point : Unsigned_32 := 0;
      Repeat : Unsigned_32 := 0;
      Reserved : Unsigned_32 := 0;
      Stamp_Us : Unsigned_64 := 0;
      Tag : Unsigned_64 := 0;
   end record with Convention => C;

   type Pointer_Action is (Pointer_Move, Pointer_Down, Pointer_Up, Pointer_Leave, Pointer_Wheel)
   with Convention => C, Size => 32;
   for Pointer_Action use
     (Pointer_Move => 0, Pointer_Down => 1, Pointer_Up => 2, Pointer_Leave => 3, Pointer_Wheel => 4);

   BUTTON_PRIMARY : constant Unsigned_32 := 1;
   BUTTON_SECONDARY : constant Unsigned_32 := 2;
   BUTTON_MIDDLE : constant Unsigned_32 := 4;

   type Pointer_Input is record
      Action : Pointer_Action := Pointer_Move;
      Button : Unsigned_32 := 0;
      Buttons : Unsigned_32 := 0;
      Modifiers : Unsigned_32 := 0;
      X, Y : Integer_32 := 0;
      Wheel_Notches : Integer_32 := 0;
      Click_Count : Unsigned_32 := 0;
      Stamp_Us : Unsigned_64 := 0;
      Tag : Unsigned_64 := 0;
   end record with Convention => C;

   type Region is record
      X, Y, W, H : Integer_32 := 0;
   end record with Convention => C;

   type Stage is
     (Input_To_Sent, Sent_To_Handled, Sent_To_Frame, Frame_To_Copy, Copy_To_Present, Input_To_Present)
   with Convention => C;
   type Stage_Stats is record
      Count, P50_Us, P90_Us, P99_Us, Max_Us : Unsigned_64 := 0;
   end record with Convention => C;
   type Stage_Table is array (Stage) of Stage_Stats with Convention => C;
   type Latency_Report is record
      Stages : Stage_Table;
      Inputs, Unshown, Frames, Damage_Pixels, Full_Frame_Pixels : Unsigned_64 := 0;
   end record with Convention => C;

   type Wake_Function is access procedure (Context : System.Address) with Convention => C;

   type Start_Options is record
      Hub_Path : System.Address := System.Null_Address;        --  char*
      Arguments : System.Address := System.Null_Address;       --  char* const*
      Argument_Count : Unsigned_32 := 0;
      Dark : Unsigned_32 := 0;
      Theme_Path : System.Address := System.Null_Address;      --  char*
      Wake : Wake_Function := null;
      Wake_Context : System.Address := System.Null_Address;
      Latency_Log : System.Address := System.Null_Address;     --  char*, may be null
      Frames_Per_Second : double := 0.0;
      Data_Directory : System.Address := System.Null_Address;  --  char*, or null: in memory
   end record with Convention => C;

   function Start (Options : Start_Options) return int
     with Import, Convention => C, External_Name => "cubit_browser_start";
   procedure Stop with Import, Convention => C, External_Name => "cubit_browser_stop";
   --  A line on the program's standard error (its logstore records): the
   --  window's progress markers (Text: NUL-terminated).
   procedure Note (Text : System.Address) with Import, Convention => C, External_Name => "cubit_browser_note";
   --  Whether Tab's page has had a frame of its own (not only the page
   --  before it, shown while it loads).
   function Page_Frame_Current (Tab : Tab_ID) return int
   with Import, Convention => C, External_Name => "cubit_browser_page_frame_current";
   --  The first tab's address the platform names, checked, copied to Into:
   --  its length (0: none, about:blank).
   function Start_URL (Into : System.Address; Maximum : size_t) return size_t
   with Import, Convention => C, External_Name => "cubit_browser_start_url";
   function Now_Us return Unsigned_64 with Import, Convention => C, External_Name => "cubit_browser_now_us";

   function New_Tab (Text : char_array; Bytes : Unsigned_32; Width, Height : Integer_32) return Tab_ID
     with Import, Convention => C, External_Name => "cubit_browser_new_tab";
   procedure Close_Tab (Tab : Tab_ID) with Import, Convention => C, External_Name => "cubit_browser_close_tab";
   procedure Load (Tab : Tab_ID; Text : char_array; Bytes : Unsigned_32)
     with Import, Convention => C, External_Name => "cubit_browser_load";
   procedure Go_Back (Tab : Tab_ID) with Import, Convention => C, External_Name => "cubit_browser_go_back";
   procedure Go_Forward (Tab : Tab_ID) with Import, Convention => C, External_Name => "cubit_browser_go_forward";
   procedure Reload (Tab : Tab_ID) with Import, Convention => C, External_Name => "cubit_browser_reload";
   procedure Stop_Loading (Tab : Tab_ID) with Import, Convention => C, External_Name => "cubit_browser_stop_loading";
   procedure Zoom (Tab : Tab_ID; Steps : Integer_32) with Import, Convention => C, External_Name => "cubit_browser_zoom";
   --  The first followed input (its Tag) the page has not shown yet, or 0
   --  (CuBit.UI.App.Hold_Inputs_From).
   function Unsettled_Input return Unsigned_64
     with Import, Convention => C, External_Name => "cubit_browser_unsettled_input";
   procedure Set_Device_Pixel_Ratio (Ratio : double)
     with Import, Convention => C, External_Name => "cubit_browser_set_device_pixel_ratio";
   procedure Toggle_Bookmark (Tab : Tab_ID)
     with Import, Convention => C, External_Name => "cubit_browser_toggle_bookmark";
   procedure Show (Tab : Tab_ID; Focused : Integer_32) with Import, Convention => C, External_Name => "cubit_browser_show";
   procedure Resize (Tab : Tab_ID; Width, Height : Integer_32)
     with Import, Convention => C, External_Name => "cubit_browser_resize";
   procedure Key (Tab : Tab_ID; Item : Key_Input) with Import, Convention => C, External_Name => "cubit_browser_key";
   procedure Pointer (Tab : Tab_ID; Item : Pointer_Input)
     with Import, Convention => C, External_Name => "cubit_browser_pointer";
   procedure Commit_Text (Tab : Tab_ID; Text : char_array; Bytes : Unsigned_32; Stamp_Us : Unsigned_64)
     with Import, Convention => C, External_Name => "cubit_browser_commit_text";
   procedure Copy_Selection (Tab : Tab_ID) with Import, Convention => C, External_Name => "cubit_browser_copy_selection";
   procedure Cut_Selection (Tab : Tab_ID) with Import, Convention => C, External_Name => "cubit_browser_cut_selection";
   procedure Undo (Tab : Tab_ID) with Import, Convention => C, External_Name => "cubit_browser_undo";
   procedure Redo (Tab : Tab_ID) with Import, Convention => C, External_Name => "cubit_browser_redo";
   procedure Paste (Tab : Tab_ID) with Import, Convention => C, External_Name => "cubit_browser_paste";
   procedure Select_All (Tab : Tab_ID) with Import, Convention => C, External_Name => "cubit_browser_select_all";
   procedure Open_Context_Link (Tab : Tab_ID)
     with Import, Convention => C, External_Name => "cubit_browser_open_context_link";
   procedure Answer_Clipboard (Request : Unsigned_64; Text : char_array; Bytes : Unsigned_32)
     with Import, Convention => C, External_Name => "cubit_browser_answer_clipboard";
   procedure Answer_Dialog (Tab : Tab_ID; Accepted : Integer_32)
     with Import, Convention => C, External_Name => "cubit_browser_answer_dialog";
   procedure Answer_Prompt (Tab : Tab_ID; Accepted : Integer_32; Text : char_array; Bytes : Unsigned_32)
     with Import, Convention => C, External_Name => "cubit_browser_answer_prompt";

   function Next_Notice (Item : out Notice) return int
     with Import, Convention => C, External_Name => "cubit_browser_next_notice";
   function State_Of (Tab : Tab_ID; Item : out Tab_State) return int
     with Import, Convention => C, External_Name => "cubit_browser_tab_state";
   function Frame_Damage (Tab : Tab_ID; Width, Height : Integer_32; Damage : out Region) return int
     with Import, Convention => C, External_Name => "cubit_browser_frame_damage";
   function Copy_Frame
     (Tab : Tab_ID; Destination : System.Address; Pitch_Bytes, Width, Height : Integer_32; Area : Region)
     return int
     with Import, Convention => C, External_Name => "cubit_browser_copy_frame";
   procedure Presented (Tab : Tab_ID; Now : Unsigned_64)
     with Import, Convention => C, External_Name => "cubit_browser_presented";
   procedure Latency (Report : out Latency_Report)
     with Import, Convention => C, External_Name => "cubit_browser_latency";

   --  The UTF-8 text of a C field, Bytes long (never past its end).
   function Text_Of (Field : char_array; Bytes : Unsigned_32) return String;
   --  Text as C characters, with a terminating NUL (the core's strings).
   --  CuBit's runtime has no Interfaces.C.To_C: these are the conversions.
   function C_String (Text : String) return char_array
     with Post => C_String'Result'Length = Text'Length + 1;
end Browser_Core;
