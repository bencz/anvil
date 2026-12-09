      * Powers of a fraction with a huge integer exponent end at once
      * with 0 (the result is far below any decimal held); at the end of
      * the 64-bit range, 2 ** -(2 ** 63) is 0 and 0.5 ** -(2 ** 63) a
      * size error.
       identification division.
       program-id. review-power-bounds.
       data division.
       working-storage section.
       01 r pic s9(5)v9(12).
       procedure division.
           compute r = 0.5 ** 1000000000
               on size error display "size error".
           display "0.5 ** 10 ** 9 " r.
           compute r = 0.5 ** 9999999999
               on size error display "size error".
           display "0.5 ** 9999999999 " r.
           compute r = 0.999999 ** 123456789012
               on size error display "size error".
           display "0.999999 ** 123456789012 " r.
           compute r = 2 ** (- (2 ** 63))
               on size error display "size error".
           display "2 ** -2 ** 63 " r.
           compute r = 0.5 ** (- (2 ** 63))
               on size error display "0.5 ** -2 ** 63: size error".
           stop run.
