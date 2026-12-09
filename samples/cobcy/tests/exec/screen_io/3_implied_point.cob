      * A screen field of a picture with an implied point shows its
      * point, so that a digit typed over another keeps the decimals:
      * 123.45 with its second digit typed over as 9 is 193.45.
       identification division.
       program-id. screen-implied-point.
       data division.
       working-storage section.
       01 amount pic 9(3)v99 value 123.45.
       01 balance pic s9(3)v9 value -12.5.
       screen section.
       01 amount-screen.
           05 pic 9(3)v99 using amount line 1 column 1.
           05 pic s9(3)v9 using balance line 2 column 1.
       procedure division.
           display amount-screen.
           accept amount-screen.
           display "amount " amount " balance " balance.
           stop run.
