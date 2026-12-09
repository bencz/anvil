      * A relation of an arithmetic expression without a value (here a
      * division by zero) is decided by no value: a run-time error.
       identification division.
       program-id. review-no-value-compare.
       data division.
       working-storage section.
       01 a pic 9 value 4.
       01 b pic 9 value 0.
       procedure division.
           display "before".
           if a / b = a
               display "equal"
           else
               display "not equal"
           end-if.
           display "after".
           stop run.
