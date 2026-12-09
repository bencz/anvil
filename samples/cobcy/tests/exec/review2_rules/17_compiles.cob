      * Forms that compile: BY VALUE of a literal to a parameter of
      * another width, BY CONTENT of a reference-modified item with
      * literal bounds, PERFORM ... n OF group TIMES, and SET ... TO FALSE
      * of a condition name with a WHEN SET TO FALSE value.
       identification division.
       program-id. review-compiles.
       data division.
       working-storage section.
       01 text-item pic x(10) value "ABCDEFGHIJ".
       01 counters.
           05 repeat-count pic 9 value 3.
       01 done-flag pic x value "N".
           88 is-done value "Y" when set to false is "N".
       procedure division.
           call "take-value" using by value 7.
           call "take-content" using by content text-item (3:4).
           perform say-once repeat-count of counters times.
           set is-done to true.
           display "flag " done-flag.
           set is-done to false.
           display "flag " done-flag.
           stop run.
       say-once.
           display "once".

       identification division.
       program-id. take-value.
       data division.
       linkage section.
       01 wide-value pic s9(18) comp-5.
       procedure division using by value wide-value.
           display "value " wide-value.
           goback.
       end program take-value.

       identification division.
       program-id. take-content.
       data division.
       linkage section.
       01 piece pic x(4).
       procedure division using piece.
           display "content " piece.
           goback.
       end program take-content.
       end program review-compiles.
