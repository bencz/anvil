      * Counters and pointers of a P picture count whole units: a tally
      * of 250 into 9PP holds 200; a POINTER of 1 at scale V9 starts at
      * the first character.
       identification division.
       program-id. review-scaled-counters.
       data division.
       working-storage section.
       01 big-text pic x(250) value all "A".
       01 hundreds pic 9pp value 0.
       01 check-value pic 9(4).
       01 target-text pic x(6) value spaces.
       01 position-item pic 9v9 value 1.
       procedure division.
           inspect big-text tallying hundreds for all "A".
           move hundreds to check-value.
           display "tally of 250 in 9PP " check-value.
           string "ABC" delimited by size into target-text
               with pointer position-item.
           display "string [" target-text "] pointer " position-item.
           stop run.
