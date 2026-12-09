      * expect: a literal cannot receive the result of GIVING
      * A literal after GIVING receives nothing: an error, not a statement
      * compiled to nothing.
       identification division.
       program-id. giving-literal.
       data division.
       working-storage section.
       01 a pic 9 value 1.
       01 b pic 9 value 2.
       procedure division.
           add a to b giving 5.
           stop run.
