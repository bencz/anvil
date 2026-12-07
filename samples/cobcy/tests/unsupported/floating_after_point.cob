      * expect: picture '$$$.$$': a floating insertion after the decimal point is not supported
       identification division.
       program-id. floating-after-point.
       data division.
       working-storage section.
       01  money  pic $$$.$$.
       procedure division.
           stop run.
