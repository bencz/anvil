      * Programs without END PROGRAM follow one another: the second is
      * not contained in the first, so it takes none of its SPECIAL-NAMES
      * (CURRENCY SIGN, DECIMAL-POINT IS COMMA).
       identification division.
       program-id. review-separate.
       environment division.
       configuration section.
       special-names.
           currency sign is "E"
           decimal-point is comma.
       data division.
       working-storage section.
       01 amount pic E9(3),99 value 12,5.
       procedure division.
           display "first " amount.
           call "second-program".
           stop run.

       identification division.
       program-id. second-program.
       data division.
       working-storage section.
       01 amount pic $9(3).99 value 12.5.
       procedure division.
           display "second " amount.
           goback.
