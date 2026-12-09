      * expect: syntax error near '1'
      * ADD CORRESPONDING takes group items: a literal is diagnosed, the compiler goes on.
       identification division.
       program-id. add-corr-literal.
       data division.
       working-storage section.
       01 g.
           05 a pic 9.
       procedure division.
           add corresponding 1 to g.
           stop run.
