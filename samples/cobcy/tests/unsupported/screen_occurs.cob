      * expect: 'cells': OCCURS in the SCREEN SECTION is not supported
      * A screen item does not repeat: OCCURS there is refused.
       identification division.
       program-id. screen-occurs.
       data division.
       screen section.
       01 grid-screen.
           05 cells value "X" occurs 3 times line 1 column plus 1.
       procedure division.
           display grid-screen.
           stop run.
