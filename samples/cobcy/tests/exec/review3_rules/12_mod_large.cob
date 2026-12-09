      * MOD floors the quotient however many digits it has, REM
      * truncates it: MOD(-(10 ** 37), 3) is 2, REM(-(10 ** 37), 3) -1.
       identification division.
       program-id. review-mod-large.
       data division.
       working-storage section.
       01 r pic s9.
       procedure division.
           compute r = function mod (- (10 ** 37), 3).
           display "mod " r.
           compute r = function rem (- (10 ** 37), 3).
           display "rem " r.
           compute r = function mod (10 ** 37, -3).
           display "mod with a negative divisor " r.
           compute r = function mod (-7, 3).
           display "mod (-7, 3) " r.
           compute r = function mod (7.5, 2).
           display "mod (7.5, 2) " r.
           stop run.
