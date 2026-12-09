      * An arithmetic expression without a value (a division by zero)
      * used as an integer, here a reference modification's start, ends
      * the program with a run-time error, as a relation does.
       identification division.
       program-id. review-integer-without-value.
       data division.
       working-storage section.
       01 text-item pic x(5) value "ABCDE".
       01 zero-item pic 9 value 0.
       01 two pic 9 value 2.
       procedure division.
           display "with a value: " text-item (two / 2 + 1 : 1).
           display "without: " text-item (two / zero-item + 1 : 1).
           display "not reached".
           stop run.
