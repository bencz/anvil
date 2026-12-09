      * In one extended DISPLAY an absolute LINE and COLUMN place an
      * operand anew, not from an earlier AT; a DISPLAY on the screen has
      * no exception (NOT ON EXCEPTION).
       identification division.
       program-id. screen-display-positions.
       procedure division.
           display "A" at 0510 "B" line 7 column 1 "C" upon crt
               on exception display "exception" upon crt
               not on exception display "no exception" line 9 column 1
                   upon crt
           end-display.
           stop run.
