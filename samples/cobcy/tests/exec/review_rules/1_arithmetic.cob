      * Exponentiation groups left to right after the unary operators;
      * a quotient or sum past 128 bits drops decimals, not its integer
      * part; a COMP-2 quotient keeps its decimals; a store into an item
      * with more decimals drops the high-order digits (or is a size
      * error with ON SIZE ERROR).
       identification division.
       program-id. review-arithmetic.
       data division.
       working-storage section.
       01 a pic 9(18) value 999999999999999999.
       01 r pic 9(18).
       01 s pic s9(5)v99.
       01 p pic s9(4).
       01 d comp-2.
       01 shown pic 9.9999.
       01 x pic 9v999.
       procedure division.
           compute p = 2 ** 3 ** 2.
           display "2 ** 3 ** 2 " p.
           compute p = -2 ** 2.
           display "-2 ** 2 " p.
           compute r = a * a / 3 / a.
           display "a * a / 3 / a " r.
           compute s = a * a + 1 / 3 - a * a.
           display "a * a + 1 / 3 - a * a " s.
           divide 3 into 1 giving d.
           move d to shown.
           display "1 / 3 in comp-2 " shown.
           compute x = a * a.
           display "a * a into 9v999 " x.
           compute x = a * a
               on size error display "size error"
               not on size error display "no size error"
           end-compute.
           stop run.
