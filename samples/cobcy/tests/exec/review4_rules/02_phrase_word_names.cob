      * FULL, AUTO, BELL, PROMPT and the other screen phrase words are
      * not reserved in COBOL-85: an item may have such a name, and a
      * DISPLAY of it displays the item.
       identification division.
       program-id. review-phrase-word-names.
       data division.
       working-storage section.
       01 full pic x(3) value "123".
       01 auto pic x(2) value "AU".
       01 bell pic x(2) value "BE".
       01 prompt pic x(2) value "PR".
       procedure division.
           display "TOTAL " full.
           display auto bell prompt.
           display "with " full " and " auto.
           stop run.
