      * A power of an integer exponent is exact whatever the exponent:
      * (-1) ** 1001 is -1, 1.0001 ** 1001 and 0.9999 ** 1001 keep their
      * digits, 2 ** -1001 is 0 to the receiver's decimals.
       identification division.
       program-id. review-power.
       data division.
       working-storage section.
       01 r pic s9(5)v9(12).
       procedure division.
           compute r = (-1) ** 1001
               on size error display "size error".
           display "(-1) ** 1001 " r.
           compute r = 1.0001 ** 1001
               on size error display "size error".
           display "1.0001 ** 1001 " r.
           compute r = 0.9999 ** 1001
               on size error display "size error".
           display "0.9999 ** 1001 " r.
           compute r = 2 ** -1001
               on size error display "size error".
           display "2 ** -1001 " r.
           compute r = 1 ** 100000000000
               on size error display "size error".
           display "1 ** 10 ** 11 " r.
           compute r = 2 ** 1001
               on size error display "2 ** 1001: size error".
           stop run.
