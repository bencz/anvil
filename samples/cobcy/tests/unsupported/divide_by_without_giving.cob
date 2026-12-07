      * expect: DIVIDE ... BY needs GIVING
      * DIVIDE a BY b needs GIVING: neither operand receives the quotient.
       identification division.
       program-id. divide-by-without-giving.
       environment division.
       data division.
       working-storage section.
       01  dividend  pic 9(4) value 12.
       01  divisor   pic 9(4) value 3.
       procedure division.
           divide dividend by divisor.
           stop run.
