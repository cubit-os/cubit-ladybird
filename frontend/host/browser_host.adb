------------------------------------------------------------------------------
--  CuBit browser
--  Copyright (C) 2026 Jon Andrew
--  SPDX-License-Identifier: GPL-3.0-or-later
------------------------------------------------------------------------------
with Ada.Streams.Stream_IO;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;

package body Browser_Host is
   use type CuBit.UI.Controls.Pointer_Action;
   use type Browser_View.Button_Kind;

   function New_Surface (Width, Height : Positive; Scale : Positive := 1) return Surface is
     ((Width => Width * Scale, Height => Height * Scale, Scale => Scale,
       Image => new Pixels'(0 .. Width * Scale * Height * Scale - 1 => 0)));

   function Canvas (S : Surface; Damage : CuBit.UI.Rect) return CuBit.UI.Canvas is
     ((addr => S.Image (0)'Address, width => S.Width / S.Scale, height => S.Height / S.Scale,
       pitch => S.Width * BYTES_PER_PIXEL, densityNumerator => S.Scale, densityDenominator => 1,
       clipEnabled => True, clip => Damage, others => <>));

   procedure Save_PPM (S : Surface; Path : String) is
      use Ada.Streams.Stream_IO;
      CHANNEL : constant := 16#100#;
      File : File_Type;
      Header : constant String :=
        "P6" & ASCII.LF & Natural'Image (S.Width) & Natural'Image (S.Height) & ASCII.LF & "255" & ASCII.LF;
      Row : String (1 .. 3 * S.Width);
   begin
      Create (File, Out_File, Path);
      String'Write (Stream (File), Header);
      for Y in 0 .. S.Height - 1 loop
         for X in 0 .. S.Width - 1 loop
            declare
               P : constant Unsigned_32 := S.Image (Y * S.Width + X);
            begin
               Row (3 * X + 1) := Character'Val (Shift_Right (P, 16) mod CHANNEL);
               Row (3 * X + 2) := Character'Val (Shift_Right (P, 8) mod CHANNEL);
               Row (3 * X + 3) := Character'Val (P mod CHANNEL);
            end;
         end loop;
         String'Write (Stream (File), Row);
      end loop;
      Close (File);
   end Save_PPM;

   function Hash (S : Surface; Area : CuBit.UI.Rect) return Unsigned_64 is
      OFFSET_BASIS : constant Unsigned_64 := 16#CBF2_9CE4_8422_2325#;
      PRIME : constant Unsigned_64 := 16#0000_0100_0000_01B3#;
      H : Unsigned_64 := OFFSET_BASIS;
   begin
      for Y in Area.y .. Natural'Min (Area.y + Area.h, S.Height) - 1 loop
         for X in Area.x .. Natural'Min (Area.x + Area.w, S.Width) - 1 loop
            H := (H xor Unsigned_64 (S.Image (Y * S.Width + X))) * PRIME;
         end loop;
      end loop;
      return H;
   end Hash;

   protected Signal is
      procedure Raise_It;
      entry Await;
   private
      Raised : Boolean := False;
   end Signal;

   protected body Signal is
      procedure Raise_It is
      begin
         Raised := True;
      end Raise_It;
      entry Await when Raised is
      begin
         Raised := False;
      end Await;
   end Signal;

   procedure Wake (Context : System.Address) is
      pragma Unreferenced (Context);
   begin
      Signal.Raise_It;
   end Wake;

   procedure Wait_For_Wake (Timeout_Us : Unsigned_64) is
      MICROSECONDS_PER_SECOND : constant := 1_000_000.0;
   begin
      select
         Signal.Await;
      or
         delay Duration (Float (Timeout_Us) / MICROSECONDS_PER_SECOND);
      end select;
   end Wait_For_Wake;

   Held_Text : Unbounded_String;

   procedure Write_Clipboard (Text : String) is
   begin
      Held_Text := To_Unbounded_String (Text);
   end Write_Clipboard;

   procedure Read_Clipboard (Text : out String; Last : out Natural) is
      Held : constant String := To_String (Held_Text);
      Count : constant Natural := Natural'Min (Held'Length, Text'Length);
   begin
      Text (Text'First .. Text'First + Count - 1) := Held (Held'First .. Held'First + Count - 1);
      Last := Text'First + Count - 1;
   end Read_Clipboard;

   function Clipboard return String is (To_String (Held_Text));

   Hovered, Captured : CuBit.UI.Controls.Control_ID := CuBit.UI.Controls.NO_CONTROL;
   Held : Boolean := False;

   procedure Pointer
     (View : in out Browser_View.View_State; UI : in out CuBit.UI.State.UI_State;
      Map : in out CuBit.UI.Controls.Control_Map; Item : Browser_View.Event)
   is
      use CuBit.UI.Controls;
      Hit_Target : constant Control_ID := Hit (Map, Item.X, Item.Y);
      Target : Control_ID;
      Changed, Handled : Boolean := False;
   begin
      if Item.Button /= Browser_View.Primary then
         --  The secondary and middle buttons capture no control.
         Browser_View.Handle (View, Item, Map);
         return;
      end if;
      if Hit_Target /= Hovered then
         if Hovered /= NO_CONTROL then
            Browser_View.Note_Damage (View, Visual_Damage (Map, Hovered));
         end if;
         if Hit_Target /= NO_CONTROL then
            Browser_View.Note_Damage (View, Visual_Damage (Map, Hit_Target));
         end if;
         Hovered := Hit_Target;
      end if;
      case Item.Action is
         when Pointer_Press =>
            if Captured /= NO_CONTROL then
               Dispatch_Pointer (Map, Captured, Pointer_Cancel, Item.X, Item.Y, Changed, Handled);
            end if;
            Captured := Hit_Target;
            Held := True;
            Target := Hit_Target;
            CuBit.UI.State.Set_Pointer (UI, Item.X, Item.Y, True, pressed => True);
         when Pointer_Release =>
            Target := Captured;
            CuBit.UI.State.Set_Pointer (UI, Item.X, Item.Y, False, released => True);
         when others =>
            Target := (if Held then Captured else NO_CONTROL);
            CuBit.UI.State.Set_Pointer (UI, Item.X, Item.Y, Held);
      end case;
      if Target /= NO_CONTROL then
         Dispatch_Pointer (Map, Target, Item.Action, Item.X, Item.Y, Changed, Handled);
         if (Handled and then Changed) or else Has_Continuous_Action (Map, Target) then
            Browser_View.Note_Damage (View, Action_Damage (Map, Target));
         elsif Item.Action /= Pointer_Move then
            Browser_View.Note_Damage (View, Visual_Damage (Map, Target));
         end if;
      end if;
      if Item.Action = Pointer_Release then
         Captured := NO_CONTROL;
         Held := False;
      end if;
      Browser_View.Handle (View, Item, Map);
   end Pointer;

end Browser_Host;
