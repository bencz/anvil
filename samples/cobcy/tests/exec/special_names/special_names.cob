      * SPECIAL-NAMES: mnemonic names for DISPLAY UPON (standard error is
      * part of the transcript), SYMBOLIC CHARACTERS; LOCAL-STORAGE set
      * afresh on every call; NEXT SENTENCE; EXIT PROGRAM in a program that
      * was not called (it does nothing); 77-level items; USAGE INDEX.
       identification division.
       program-id. special-names-test.
       environment division.
       configuration section.
       special-names.
           syserr is error-output
           sysout is normal-output
           symbolic characters star-char is 43
                               dollar-char is 37.
       data division.
       working-storage section.
       77 counter pic 9 value 0.
       01 saved-index usage is index.
       01 table-area.
           05 cell pic x occurs 3 times indexed by cx.
       procedure division.
           display "to standard output" upon normal-output.
           display "to standard error" upon error-output.
           display star-char dollar-char star-char.
           call "local-counter".
           call "local-counter".
           if counter = 0
               next sentence
           else
               display "wrong"
           end-if
           display "skipped by NEXT SENTENCE".
           display "after the sentence".
           set cx to 2.
           set saved-index to cx.
           set cx to 1.
           set cx to saved-index.
           move "abc" to table-area.
           display "index kept " cell(cx).
           exit program.
           display "EXIT PROGRAM of the main program goes on".
           stop run.

       identification division.
       program-id. local-counter.
       data division.
       working-storage section.
       01 kept pic 9 value 0.
       local-storage section.
       01 fresh pic 9 value 0.
       procedure division.
           add 1 to kept fresh.
           display "kept " kept " fresh " fresh.
           goback.
       end program local-counter.
