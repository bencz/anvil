      * A function result past 38 digits has no value: its store is a
      * size error (ON SIZE ERROR taken, the receiver unchanged), a use
      * without a size error (a MOVE) a run-time error.  A result of many
      * decimals (VARIANCE) is a value still.
       identification division.
       program-id. review-function-past-38.
       data division.
       working-storage section.
       01 result-item pic 9(5) value 7.
       procedure division.
           compute result-item = function factorial (40)
               on size error display "factorial (40): size error"
               not on size error display "factorial (40): no size error"
           end-compute.
           display "unchanged " result-item.
           compute result-item = function sum (
               function factorial (33)
               function factorial (33)
               function factorial (33)
               function factorial (33)
               function factorial (33)
               function factorial (33)
               function factorial (33)
               function factorial (33)
               function factorial (33)
               function factorial (33)
               function factorial (33)
               function factorial (33))
               on size error display "sum past 38 digits: size error"
           end-compute.
           compute result-item = function factorial (5)
               on size error display "factorial (5): size error"
           end-compute.
           display "factorial (5) " result-item.
      * VARIANCE keeps its value however many decimals its mean has.
           display "variance (1, 1, 5) " function variance (1, 1, 5).
           move function factorial (40) to result-item.
           display "not reached".
           stop run.
