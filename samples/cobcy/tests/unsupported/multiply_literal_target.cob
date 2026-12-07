      * expect: a literal receives the result only with GIVING
      * MULTIPLY a BY b stores into b, which must be an item: a literal
      * there is no receiving field.
       identification division.
       program-id. multiply-literal-target.
       environment division.
       data division.
       working-storage section.
       01  amount  pic 9(4) value 12.
       procedure division.
           multiply amount by 2.
           stop run.
