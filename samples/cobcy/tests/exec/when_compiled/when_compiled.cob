      * WHEN-COMPILED returns the time -compile-time= gives (the .flags
      * file), in UTC: YYYYMMDDHHMMSS, hundredths 00 and the offset +0000.
       identification division.
       program-id. when_compiled.
       data division.
       working-storage section.
       01 stamp pic x(21).
       procedure division.
           move function when-compiled to stamp.
           display stamp.
           display function integer-of-date(
               function numval(stamp(1:8))).
           stop run.
