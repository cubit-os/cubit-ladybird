------------------------------------------------------------------------------
--  CuBit Ladybird port
--  Copyright (C) 2026 Jon Andrew
--  SPDX-License-Identifier: GPL-3.0-or-later
------------------------------------------------------------------------------
with Ada.Unchecked_Conversion;
with CuBit.Audio;
with CuBit.Handles;
with CuBit.Handles.C_ABI;
with CuBit.Handles.IPC;
with CuBit.Handles.Memory_Objects;

package body CuBit_Audio_Bridge is
   package Audio renames CuBit.Audio;
   use type Interfaces.Unsigned_32;
   use type Interfaces.C.unsigned;
   use type Interfaces.Integer_64;
   use type CuBit.Handles.Endpoint;
   use type CuBit.Handles.Process;

   function Startup_Endpoint (Name : System.Address) return CuBit.Handles.C_ABI.C_Endpoint
   with Import, Convention => C, External_Name => "cubit_startup_endpoint";

   function Startup_Self_Process return CuBit.Handles.C_ABI.C_Process
   with Import, Convention => C, External_Name => "cubit_startup_self_process";

   Mixer_Name : aliased constant String := "mixer" & ASCII.NUL;

   Stream : Audio.StreamHandle := Audio.NULL_STREAM;

   function To_Volume is new Ada.Unchecked_Conversion (Interfaces.Unsigned_32, Audio.Volume);

   function Open (Sample_Rate : Interfaces.Unsigned_32; Channels : Interfaces.Unsigned_16)
     return Interfaces.C.int is
   begin
      if Audio.isValid (Stream) then
         return 1;
      end if;
      declare
         Self_C : constant CuBit.Handles.C_ABI.C_Process := Startup_Self_Process;
         Self_P : constant CuBit.Handles.Process := CuBit.Handles.C_ABI.To_Process (Self_C);
         Found : constant CuBit.Handles.Endpoint :=
           CuBit.Handles.C_ABI.To_Endpoint (Startup_Endpoint (Mixer_Name'Address));
      begin
         if Self_P = CuBit.Handles.No_Process or else Found = CuBit.Handles.No_Endpoint then
            return 0;
         end if;
         CuBit.Handles.IPC.Use_Self_Process (Self_C.Opaque);
         CuBit.Handles.Memory_Objects.Use_Self_Process (Self_P);
         Audio.Bind (Found);
      end;
      Stream := Audio.open (Sample_Rate, Channels);
      return (if Audio.isValid (Stream) then 1 else 0);
   end Open;

   function Write (Data : System.Address; Frames : Interfaces.C.unsigned)
     return Interfaces.C.unsigned is
      Wrote : Natural;
   begin
      if not Audio.isValid (Stream) or else Frames > Interfaces.C.unsigned (Natural'Last) then
         return 0;
      end if;
      Wrote := Audio.write (Stream, Data, Natural (Frames));
      if Wrote > 0 then
         Audio.notify;
      end if;
      return Interfaces.C.unsigned (Wrote);
   end Write;

   function Queued return Interfaces.Integer_64 is
   begin
      if not Audio.isValid (Stream) then
         return -1;
      end if;
      declare
         State : constant Audio.Playback_Status := Audio.Playback (Stream);
      begin
         return (if State.Valid then
            Interfaces.Integer_64 (State.Ring_Frames + State.Device_Frames) else -1);
      end;
   end Queued;

   function Ring_Free return Interfaces.C.unsigned is
   begin
      if not Audio.isValid (Stream) then
         return 0;
      end if;
      declare
         Stats : constant Audio.Stream_Statistics := Audio.Statistics (Stream);
      begin
         if not Stats.Valid or else Stats.Queued_Frames >= Stats.Capacity_Frames then
            return 0;
         end if;
         return Interfaces.C.unsigned (Stats.Capacity_Frames - Stats.Queued_Frames);
      end;
   end Ring_Free;

   function Capacity return Interfaces.Integer_64 is
   begin
      if not Audio.isValid (Stream) then
         return -1;
      end if;
      declare
         State : constant Audio.Playback_Status := Audio.Playback (Stream);
      begin
         return (if State.Valid then
            Interfaces.Integer_64 (State.Ring_Capacity_Frames + State.Device_Capacity_Frames) else -1);
      end;
   end Capacity;

   procedure Start is
   begin
      if Audio.isValid (Stream) then
         Audio.start (Stream);
      end if;
   end Start;

   procedure Pause is
   begin
      if Audio.isValid (Stream) then
         Audio.pause (Stream);
      end if;
   end Pause;

   procedure Stop is
   begin
      if Audio.isValid (Stream) then
         Audio.stop (Stream);
      end if;
   end Stop;

   procedure Set_Volume (Fixed_16_16 : Interfaces.Unsigned_32) is
      Clamped : constant Interfaces.Unsigned_32 :=
        (if Fixed_16_16 > 131_072 then 131_072 else Fixed_16_16);
   begin
      if Audio.isValid (Stream) then
         Audio.setVolume (Stream, To_Volume (Clamped));
      end if;
   end Set_Volume;

   procedure Close is
   begin
      if Audio.isValid (Stream) then
         Audio.close (Stream);
      end if;
   end Close;
end CuBit_Audio_Bridge;
