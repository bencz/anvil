      * A function argument without a value (here 4 / 0) is no argument:
      * a run-time error, not SQRT(4).
       identification division.
       program-id. review-no-value-argument.
       data division.
       working-storage section.
       01 a pic 9 value 4.
       01 b pic 9 value 0.
       01 r pic 9v99.
       procedure division.
           display "before".
           compute r = function sqrt (a / b).
           display "after " r.
           stop run.
