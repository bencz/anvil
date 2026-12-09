      * SEARCH ALL with the key written on the right of its relation, and
      * over a table of variable length (OCCURS DEPENDING ON): only the
      * occurrences the table holds are searched.
       identification division.
       program-id. review-search-all.
       data division.
       working-storage section.
       01 entry-count pic 9 value 4.
       01 entry-table.
           05 entries occurs 1 to 6 depending on entry-count
               ascending key is entry-key indexed by idx.
               10 entry-key pic 9(3).
               10 entry-name pic x(5).
       01 wanted pic 9(3).
       procedure division.
           move 6 to entry-count.
           move "010ten  020twnty030thrty040forty050fifty060sixty"
               to entry-table.
           move 4 to entry-count.
           move 30 to wanted.
           search all entries
               at end display "30 not found"
               when wanted = entry-key (idx)
                   display "30 found: " entry-name (idx)
           end-search.
           move 50 to wanted.
           search all entries
               at end display "50 not found: past the 4 entries held"
               when entry-key (idx) = wanted
                   display "50 found: " entry-name (idx)
           end-search.
           stop run.
