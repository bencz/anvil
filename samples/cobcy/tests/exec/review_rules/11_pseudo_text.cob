      * Pseudo-text closes right after a picture string ("X(5)==").
       identification division.
       program-id. review-pseudo-text.
       data division.
       working-storage section.
       01  text-test-1 copy pseudo
                   replacing ==02 TST-FLD-1 PICTURE 9(5). 02 FILLER
                             PICTURE X(5)==
                   by        ==02 FILLER PICTURE X(5).  02 TXT-FLD-1
                             PIC 9(5)==.
       procedure division.
           move all "A" to text-test-1.
           move 12345 to txt-fld-1.
           display "replaced " text-test-1.
           stop run.
