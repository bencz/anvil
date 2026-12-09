      * SET of index names and items, SEARCH (serial: from the index's
      * current value, VARYING another item, AT END) and SEARCH ALL (binary
      * search on ascending, descending and composite keys).
       identification division.
       program-id. search-tables.
       data division.
       working-storage section.
       01 table-data.
           05 table-entry occurs 5 times ascending key is entry-code
                          indexed by ix.
               10 entry-code pic 999.
               10 entry-name pic x(6).
       01 pairs.
           05 pair occurs 4 times ascending key is p-major p-minor
                   indexed by px.
               10 p-major pic 9.
               10 p-minor pic 9.
               10 p-name pic x(3).
       01 desc-table.
           05 d-entry occurs 4 times descending key is d-val
                      indexed by dx.
               10 d-val pic 99.
       01 found-at pic 9.
       01 counter pic 9 value 0.
       procedure division.
           move "100one   200two   300three 400four  500five  "
               to table-data.
           move "11aa 12ab 21ba 25be " to pairs.
           move "40302010" to desc-table.
           search all table-entry
               at end display "250 not found"
               when entry-code(ix) = 250 display "wrong"
           end-search.
           search all table-entry
               at end display "wrong"
               when entry-code(ix) = 300 display "found " entry-name(ix)
           end-search.
           set found-at to ix.
           display "at " found-at.
           set ix to 1.
           search table-entry varying counter
               at end display "wrong"
               when entry-name(ix) = "four"
                   display "serial " counter " " entry-code(ix)
           end-search.
           set ix to 4.
           search table-entry
               when entry-code(ix) > 450 display "from 4: " entry-code(ix)
           end-search.
           set ix to 6.
           search table-entry
               at end display "past the end"
               when entry-code(ix) = 0 display "wrong"
           end-search.
           search all pair
               at end display "no pair"
               when p-major(px) = 2 and p-minor(px) = 1
                   display "pair " p-name(px)
           end-search.
           search all d-entry
               at end display "wrong"
               when d-val(dx) = 10 display "descending found"
           end-search.
           set dx to 2.
           set px to dx.
           display "pair 2 " p-name(px).
           stop run.
