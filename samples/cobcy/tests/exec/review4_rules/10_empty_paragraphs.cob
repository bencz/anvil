      * SOURCE-COMPUTER and OBJECT-COMPUTER without their entry: the
      * next paragraph (SPECIAL-NAMES here) is read as one.
       identification division.
       program-id. review-empty-paragraphs.
       environment division.
       configuration section.
       source-computer.
       object-computer.
       special-names.
           decimal-point is comma.
       data division.
       working-storage section.
       01 amount pic 9(3)v99 value 12,5.
       01 shown pic zz9,99.
       procedure division.
           move amount to shown.
           display "decimal point is comma: " shown.
           stop run.
