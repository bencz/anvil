      * DIVIDE a INTO a COMP-2 item keeps the quotient's decimals, as
      * DIVIDE ... GIVING and COMPUTE do.
       identification division.
       program-id. review-divide-into-float.
       data division.
       working-storage section.
       01 f comp-2.
       01 shown pic 9(4).9(6).
       procedure division.
           move 2000 to f.
           divide 3000 into f.
           move f to shown.
           display "2000 / 3000 " shown.
           move 1 to f.
           divide 2000000000000000 into f.
           compute f = f * 1000000000000000.
           move f to shown.
           display "1 / 2 * 10 ** 15, times 10 ** 15 " shown.
           stop run.
