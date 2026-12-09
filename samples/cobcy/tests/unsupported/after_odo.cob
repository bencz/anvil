      * expect: 'tail' follows a table of variable size
      * OCCURS DEPENDING ON ends its record: nothing may follow the table.
       identification division.
       program-id. after-odo.
       data division.
       working-storage section.
       01 n pic 9 value 2.
       01 rec.
           05 t pic x occurs 1 to 5 depending on n.
           05 tail pic x.
       procedure division.
           display rec.
           stop run.
