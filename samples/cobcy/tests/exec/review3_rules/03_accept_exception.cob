      * ACCEPT from the console takes ON EXCEPTION at the end of the
      * input (the item unchanged); ACCEPT FROM DATE, TIME, LINES and
      * COLUMNS have no exception and take NOT ON EXCEPTION.
       identification division.
       program-id. review-accept-exception.
       data division.
       working-storage section.
       01 input-line pic x(10) value spaces.
       01 at-end pic x value "N".
       01 line-count pic 9 value 0.
       01 today pic 9(8).
       01 screen-lines pic 9(3).
       procedure division.
           perform until at-end = "Y"
               accept input-line
                   on exception move "Y" to at-end
                   not on exception add 1 to line-count
                       display "line [" input-line "]"
               end-accept
           end-perform.
           display "lines " line-count " last [" input-line "]".
           accept today from date yyyymmdd
               on exception display "date: exception"
               not on exception display "date: no exception"
           end-accept.
           accept screen-lines from lines
               on exception display "lines: exception"
               not on exception display "lines: no exception"
           end-accept.
           stop run.
