      * expect: a screen position or color is an unsigned integer
      * A screen position is a line or column number, never negative.
       identification division.
       program-id. screen-negative-line.
       data division.
       screen section.
       01 bad-screen.
           05 value "X" line -3 column 1.
       procedure division.
           display bad-screen.
           stop run.
