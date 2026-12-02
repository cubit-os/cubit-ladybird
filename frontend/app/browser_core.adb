------------------------------------------------------------------------------
--  CuBit browser
--  Copyright (C) 2026 Jon Andrew
--  SPDX-License-Identifier: GPL-3.0-or-later
------------------------------------------------------------------------------
package body Browser_Core is
   function Text_Of (Field : char_array; Bytes : Unsigned_32) return String is
      Count : constant Natural := Natural (Unsigned_32'Min (Bytes, Unsigned_32 (Field'Length)));
      Result : String (1 .. Count);
   begin
      for K in 1 .. Count loop
         Result (K) := Character'Val (char'Pos (Field (Field'First + size_t (K) - 1)));
      end loop;
      return Result;
   end Text_Of;
   function C_String (Text : String) return char_array is
      Result : char_array (0 .. size_t (Text'Length)) := [others => nul];
   begin
      for K in Text'Range loop
         Result (size_t (K - Text'First)) := char'Val (Character'Pos (Text (K)));
      end loop;
      return Result;
   end C_String;
end Browser_Core;
