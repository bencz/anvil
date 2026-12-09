      * expect: OCCURS: 3000000000 has more than 9 digits
      * An integer of the source is bounded: no count wraps around.
       identification division.
       program-id. occurs-count-width.
       data division.
       working-storage section.
       01 tables.
           05 entry-item pic x occurs 3000000000 times.
       procedure division.
           stop run.
