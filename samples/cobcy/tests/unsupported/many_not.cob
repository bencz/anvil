      * expect: a condition expected
      * A condition of more NOT words than the parser looks ahead (1,024)
      * is a syntax error, never a read past its lookahead.
       identification division.
       program-id. many-not.
       data division.
       working-storage section.
       01 a pic 9 value 1.
       procedure division.
           if a is
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not not not not not
               not not not not not not not not
               = 1 display "equal".
           stop run.
