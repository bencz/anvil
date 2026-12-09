      * CANCEL of an identifier finds the program as CALL does (case and
      * blanks aside); a cancelled program and an INITIAL one start with
      * their working storage and their GO TO statements as written
      * (ALTER undone).
       identification division.
       program-id. review-cancel.
       data division.
       working-storage section.
       01 program-name pic x(12) value "  SUB-ALTER".
       procedure division.
           call "sub-alter".
           call "sub-alter".
           cancel program-name.
           call "sub-alter".
           call "sub-initial".
           call "sub-initial".
           stop run.

       identification division.
       program-id. sub-alter.
       data division.
       working-storage section.
       01 calls pic 9 value 0.
       procedure division.
       begin-here.
           add 1 to calls.
           display "sub-alter call " calls.
           go to choose.
       choose.
           go to first-way.
       first-way.
           display "first way".
           alter choose to proceed to second-way.
           goback.
       second-way.
           display "second way".
           goback.
       end program sub-alter.

       identification division.
       program-id. sub-initial is initial.
       data division.
       working-storage section.
       01 calls pic 9 value 0.
       procedure division.
       begin-here.
           add 1 to calls.
           display "sub-initial call " calls.
           go to choose.
       choose.
           go to first-way.
       first-way.
           display "first way".
           alter choose to proceed to second-way.
           goback.
       second-way.
           display "second way".
           goback.
       end program sub-initial.
