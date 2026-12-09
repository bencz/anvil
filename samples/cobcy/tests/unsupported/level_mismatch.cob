      * expect: level 3 matches no open level (the items it follows are level 5)
      * A level below the one before it must be the level of an entry
      * still open (ISO 1989): 03 after 05 and 10 under an 01 whose items
      * are 05 is none.
       identification division.
       program-id. level-mismatch.
       data division.
       working-storage section.
       01 record-item.
           05 first-item.
               10 inner-item pic x.
           03 stray-item pic x.
       procedure division.
           stop run.
