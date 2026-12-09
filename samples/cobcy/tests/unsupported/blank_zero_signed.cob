      * expect: 'amount': BLANK WHEN ZERO on a signed or P-scaled numeric item is not supported
      * A signed item edited for BLANK WHEN ZERO would lose its sign.
       identification division.
       program-id. blank-zero-signed.
       data division.
       working-storage section.
       01 amount pic s9(3) blank when zero value -5.
       procedure division.
           display amount.
           stop run.
