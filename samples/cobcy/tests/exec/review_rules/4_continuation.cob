      * A literal continued over three lines keeps the blanks to
      * column 72 of every line it is open on, the middle one too.
       identification division.
       program-id. review-continuation.
       data division.
       working-storage section.
       01 long-text pic x(150) value "AAAA
      -    "BBBB
      -    "CCCC".
       01 blanks pic 999.
       procedure division.
           inspect long-text tallying blanks for all spaces.
           display long-text (1:4) " " long-text (35:4) " "
               long-text (95:4) " " blanks.
           stop run.
