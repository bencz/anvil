      * Screen clauses whose values are identifiers (LINE, COLUMN, a
      * color), a field FROM a table element, ACCEPT ... ON EXCEPTION
      * with a function key, a TIMEOUT (a key typed ahead still comes),
      * ACCEPT FROM LINES and COLUMNS, and a screen of a called program
      * USING its LINKAGE item.
       identification division.
       program-id. screen-clauses.
       environment division.
       configuration section.
       special-names.
           crt status is key-status.
       data division.
       working-storage section.
       01 row-number pic 99 value 3.
       01 column-number pic 99 value 5.
       01 color-number pic 9 value 4.
       01 names.
           05 name-entry pic x(6) occurs 3.
       01 which pic 9 value 2.
       01 key-status pic 9(4).
       01 screen-lines pic 999.
       01 screen-columns pic 999.
       01 reply pic x(3).
       01 shared pic x(5) value "share".
       01 signed-number pic s9(3) value -12.
       screen section.
       01 moving-screen.
           05 value "Moved" line row-number column column-number
              foreground-color color-number.
           05 pic x(6) from name-entry (which) line plus 1 column 1.
           05 pic s9(3) from signed-number line plus 1 column 1.
           05 reverse line 17 col 1 value "Rev".
       procedure division.
           move "first" to name-entry (1).
           move "second" to name-entry (2).
           display moving-screen.
           accept reply at line 10 column 1
               on exception display "exception " key-status
               not on exception display "no exception"
           end-accept.
           accept reply at line 11 column 1 with timeout after 0.
           display "after timeout " key-status.
           accept screen-lines from lines.
           accept screen-columns from columns.
           display "size " screen-lines " x " screen-columns.
           call "edit-shared" using shared.
           display "shared " shared.
           stop run.

       identification division.
       program-id. edit-shared.
       data division.
       working-storage section.
       01 tag-item pic x(3).
       linkage section.
       01 value-shared pic x(5).
       screen section.
       01 shared-screen.
           05 value "Shared:" line 20 column 1.
           05 pic x(5) using value-shared column plus 2.
           05 pic x(3) to tag-item prompt character "→" column plus 2.
       procedure division using value-shared.
           accept shared-screen.
           goback.
       end program edit-shared.
