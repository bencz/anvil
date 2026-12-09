      * CALL of an identifier finds a program by the rule a static CALL
      * uses: the name made a symbol ("MY.PROG" is my_prog, "1ABC" is
      * _1abc).
       identification division.
       program-id. review-call-names.
       data division.
       working-storage section.
       01 target pic x(10).
       procedure division.
           move "MY.PROG" to target.
           call target.
           move "1abc" to target.
           call target.
           stop run.

       identification division.
       program-id. "MY.PROG".
       procedure division.
           display "in MY.PROG".
           goback.
       end program "MY.PROG".

       identification division.
       program-id. "1ABC".
       procedure division.
           display "in 1ABC".
           goback.
       end program "1ABC".
       end program review-call-names.
