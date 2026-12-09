      * expect: 'entry-item' takes the group past 1073741824 bytes
      * An item is at most 1 GiB with its occurrences.
       identification division.
       program-id. occurs-size.
       data division.
       working-storage section.
       01 tables.
           05 entry-item pic x(2) occurs 999999999 times.
       procedure division.
           stop run.
