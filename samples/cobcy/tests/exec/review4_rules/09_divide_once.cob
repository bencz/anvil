      * DIVIDE ... REMAINDER evaluates each operand once: FUNCTION
      * RANDOM as the divisor draws one number of its sequence.
       identification division.
       program-id. review-divide-once.
       data division.
       working-storage section.
       01 seeded pic 9v9(8).
       01 quotient pic 9(5).
       01 remainder-item pic 9v9(8).
       01 next-draw pic 9v9(8).
       01 second-draw pic 9v9(8).
       procedure division.
           compute seeded = function random (7).
           divide function random into 100 giving quotient
               remainder remainder-item.
           compute next-draw = function random.
           compute seeded = function random (7).
           compute second-draw = function random.
           compute second-draw = function random.
           if next-draw = second-draw
               display "the divisor drawn once"
           else
               display "the divisor drawn more than once"
           end-if.
           stop run.
