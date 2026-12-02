------------------------------------------------------------------------------
--  CuBit browser
--  Copyright (C) 2026 Jon Andrew
--  SPDX-License-Identifier: GPL-3.0-or-later
--
--  The Ada secondary stack of a program whose main is not Ada: one stack,
--  for the one thread that runs Ada code (the window's main thread). The
--  link wraps the runtime's getter with this one
--  (--wrap=__gnat_get_secondary_stack), as Servo's shell does.
------------------------------------------------------------------------------
with System.Secondary_Stack;

package Browser_Secondary_Stack with SPARK_Mode => Off is
   function Get return System.Secondary_Stack.SS_Stack_Ptr
     with Export, Convention => C, External_Name => "__wrap___gnat_get_secondary_stack";
end Browser_Secondary_Stack;
