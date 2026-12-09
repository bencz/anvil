      * A one-character item passed BY VALUE arrives as its character.
       identification division.
       program-id. review-by-value-char.
       data division.
       working-storage section.
       01 letter pic x value "A".
       procedure division.
           call "take-letter" using by value letter.
           stop run.

       identification division.
       program-id. take-letter.
       data division.
       linkage section.
       01 received pic x.
       procedure division using by value received.
           display "received " received.
           goback.
       end program take-letter.
       end program review-by-value-char.
