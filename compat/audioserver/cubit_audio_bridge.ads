------------------------------------------------------------------------------
--  CuBit Ladybird port
--  Copyright (C) 2026 Jon Andrew
--  SPDX-License-Identifier: GPL-3.0-or-later
--
--  Zero-elaboration C bridge over CuBit.Audio for Ladybird's AudioServer.
------------------------------------------------------------------------------
with Interfaces;
with Interfaces.C;
with System;

package CuBit_Audio_Bridge is
   function Open (Sample_Rate : Interfaces.Unsigned_32; Channels : Interfaces.Unsigned_16)
     return Interfaces.C.int
   with Export, Convention => C, External_Name => "cubit_audio_open";

   function Write (Data : System.Address; Frames : Interfaces.C.unsigned)
     return Interfaces.C.unsigned
   with Export, Convention => C, External_Name => "cubit_audio_write";

   function Queued return Interfaces.Integer_64
   with Export, Convention => C, External_Name => "cubit_audio_queued";

   function Ring_Free return Interfaces.C.unsigned
   with Export, Convention => C, External_Name => "cubit_audio_ring_free";

   function Capacity return Interfaces.Integer_64
   with Export, Convention => C, External_Name => "cubit_audio_capacity";

   procedure Start
   with Export, Convention => C, External_Name => "cubit_audio_start";

   procedure Pause
   with Export, Convention => C, External_Name => "cubit_audio_pause";

   procedure Stop
   with Export, Convention => C, External_Name => "cubit_audio_stop";

   --  Volume in fixed-point 16.16 (0 = silent, 65536 = 1.0, 131072 = 2.0).
   procedure Set_Volume (Fixed_16_16 : Interfaces.Unsigned_32)
   with Export, Convention => C, External_Name => "cubit_audio_set_volume";

   procedure Close
   with Export, Convention => C, External_Name => "cubit_audio_close";
end CuBit_Audio_Bridge;
