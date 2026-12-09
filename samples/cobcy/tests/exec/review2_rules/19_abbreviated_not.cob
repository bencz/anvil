      * Abbreviated combined relations with NOT (ISO 1989): NOT before a
      * relational operator is part of it, the subject and operator are
      * carried to each object; NOT before an object alone negates that
      * abbreviated relation.
       identification division.
       program-id. review-abbreviated-not.
       data division.
       working-storage section.
       01 a pic 9 value 2.
       procedure division.
           if a not = 1 and 2
               display "1 wrong" else display "1 right: a <> 1 and a <> 2"
           end-if.
           if a > 1 and not 3
               display "2 right: a > 1 and not a > 3" else display "2 wrong"
           end-if.
           if a = 1 or not = 3
               display "3 right: a = 1 or a <> 3" else display "3 wrong"
           end-if.
           if not a = 1 or 2
               display "4 right: not a = 1, or a = 2" else display "4 wrong"
           end-if.
           if a = 1 or 3 or 5
               display "5 wrong" else display "5 right: a is none of 1, 3, 5"
           end-if.
           stop run.
