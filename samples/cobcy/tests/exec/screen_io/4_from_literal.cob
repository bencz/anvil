      * A field FROM a literal TO an item shows the literal and gives it
      * to the item when nothing is typed; CR typed in a numeric field
      * makes the number negative.
       identification division.
       program-id. screen-from-literal.
       data division.
       working-storage section.
       01 code-item pic x(4) value spaces.
       01 amount pic s9(3)v99 value 0.
       screen section.
       01 entry-screen.
           05 pic x(4) from "ABCD" to code-item line 1 column 1.
           05 pic s9(3)v99 using amount line 2 column 1.
       procedure division.
           display entry-screen.
           accept entry-screen.
           display "code [" code-item "] amount " amount.
           if amount < 0
               display "negative"
           end-if.
           stop run.
