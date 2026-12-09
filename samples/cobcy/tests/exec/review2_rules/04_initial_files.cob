      * CANCEL closes the files the program left open, and so does a new
      * call of an INITIAL program (OPEN gives 00 again, not 41); a
      * program an INITIAL program contains starts in its initial state.
       identification division.
       program-id. review-initial-files.
       procedure division.
           call "keeps-open".
           cancel "keeps-open".
           call "keeps-open".
           call "initial-open".
           call "initial-open".
           stop run.

       identification division.
       program-id. keeps-open.
       environment division.
       input-output section.
       file-control.
           select kept assign to "kept.dat"
               organization is line sequential
               file status is kept-status.
       data division.
       file section.
       fd kept.
       01 kept-line pic x(10).
       working-storage section.
       01 kept-status pic xx.
       procedure division.
           open output kept.
           display "keeps-open open " kept-status.
           goback.
       end program keeps-open.

       identification division.
       program-id. initial-open is initial.
       environment division.
       input-output section.
       file-control.
           select fresh assign to "fresh.dat"
               organization is line sequential
               file status is fresh-status.
       data division.
       file section.
       fd fresh.
       01 fresh-line pic x(10).
       working-storage section.
       01 fresh-status pic xx.
       procedure division.
           open output fresh.
           display "initial-open open " fresh-status.
           call "contained".
           goback.

       identification division.
       program-id. contained.
       data division.
       working-storage section.
       01 calls pic 9 value 0.
       procedure division.
           add 1 to calls.
           display "contained call " calls.
           goback.
       end program contained.
       end program initial-open.
       end program review-initial-files.
