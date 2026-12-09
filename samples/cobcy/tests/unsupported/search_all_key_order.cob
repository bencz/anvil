      * expect: SEARCH ALL: WHEN tests a KEY without 'first-key', a KEY declared before it
      * ISO 1989: a SEARCH ALL that tests a KEY tests the KEYs before it.
       identification division.
       program-id. search-all-key-order.
       data division.
       working-storage section.
       01 entry-table.
           05 entries occurs 3 ascending key is first-key second-key
               indexed by idx.
               10 first-key pic 9.
               10 second-key pic 9.
       procedure division.
           search all entries
               when second-key (idx) = 2 display "found"
           end-search.
           stop run.
