------------------------------------------------------------------------------
--  CuBit browser
--  Copyright (C) 2026 Jon Andrew
--  SPDX-License-Identifier: GPL-3.0-or-later
------------------------------------------------------------------------------
with System.Parameters;

package body Browser_Secondary_Stack is
   package SS renames System.Secondary_Stack;
   Scratch : aliased SS.SS_Stack (System.Parameters.Runtime_Default_Sec_Stack_Size);
   STACK_ALIGNMENT : constant := 16;
   for Scratch'Alignment use STACK_ALIGNMENT;
   Initialized : Boolean := False;

   function Get return SS.SS_Stack_Ptr is
   begin
      --  SS_Init only sets the runtime's counters; past Scratch the runtime
      --  grows the stack in chunks. Asked first by every allocating or
      --  marking runtime entry, elaboration's included.
      if not Initialized then
         declare
            Stack : SS.SS_Stack_Ptr := Scratch'Access;
         begin
            SS.SS_Init (Stack);
         end;
         Initialized := True;
      end if;
      return Scratch'Access;
   end Get;
end Browser_Secondary_Stack;
