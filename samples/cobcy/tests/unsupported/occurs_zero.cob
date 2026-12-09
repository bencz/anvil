      * expect: OCCURS 0: a table has at least one occurrence
      * Only the minimum of OCCURS ... TO ... DEPENDING ON may be 0.
       identification division.
       program-id. occurs-zero.
       data division.
       working-storage section.
       01 tables.
           05 entry-item pic x occurs 0 times.
       procedure division.
           stop run.
