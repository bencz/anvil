      * Tables (nested OCCURS, subscripts, index names with relative
      * subscripts, OCCURS DEPENDING ON), REDEFINES, RENAMES, condition
      * names, JUSTIFIED RIGHT, BLANK WHEN ZERO, VALUE ALL, a group VALUE
      * and SYNCHRONIZED.
       identification division.
       program-id. data-structures.
       data division.
       working-storage section.
       01 table-area.
           05 row occurs 3 times indexed by r.
               10 cell pic 99 occurs 4 times indexed by c.
       01 i pic 9.
       01 j pic 9.
       01 odo-count pic 9 value 2.
       01 odo-record.
           05 odo-head pic x(3) value "HDR".
           05 odo-item pic x(2) occurs 1 to 5 times
                      depending on odo-count.
       01 copy-target pic x(20).
       01 date-text pic x(8) value "20261207".
       01 date-parts redefines date-text.
           05 year-part pic 9(4).
           05 month-part pic 99.
           05 day-part pic 99.
       01 whole-record.
           05 part-a pic x(3) value "AAA".
           05 part-b pic x(3) value "BBB".
           05 part-c pic x(3) value "CCC".
       66 a-thru-b renames part-a thru part-b.
       66 only-c renames part-c.
       01 traffic pic x value "G".
           88 is-green value "G".
           88 is-stop values "R" "Y".
           88 is-valid values are "G" "R" thru "Y".
       01 grade pic 999 value 85.
           88 passing value 60 thru 100.
           88 perfect value 100.
       01 right-text pic x(6) justified right.
       01 blank-zero pic zzz9 blank when zero.
       01 stars pic x(5) value all "*".
       01 group-value value "xy12".
           05 gv-a pic x(2).
           05 gv-b pic 9(2).
       01 sync-group.
           05 sg-byte pic x.
           05 sg-word pic s9(9) comp-5 sync.
       procedure division.
           perform varying i from 1 by 1 until i > 3
               perform varying j from 1 by 1 until j > 4
                   compute cell(i, j) = i * 10 + j
               end-perform
           end-perform.
           display "row 2: " row(2).
           set r to 3.
           set c to 2.
           display "cell(r, c + 1) " cell(r, c + 1).
           display "cell(r - 1, c) " cell(r - 1, c).
           set r down by 1.
           set c up by 2.
           display "after set " cell(r, c).
           move "AA" to odo-item(1).
           move "BB" to odo-item(2).
           move 4 to odo-count.
           move "CC" to odo-item(3).
           move "DD" to odo-item(4).
           move 2 to odo-count.
           move odo-record to copy-target.
           display "[" copy-target "]".
           move 4 to odo-count.
           move odo-record to copy-target.
           display "[" copy-target "]".
           display "length " function length(odo-record).
           display year-part "/" month-part "/" day-part.
           move "1999" to year-part.
           display date-text.
           display a-thru-b " " only-c.
           move "xyz" to only-c.
           display whole-record.
           if is-green display "green".
           set is-stop to true.
           display traffic.
           if is-stop display "stop".
           move "S" to traffic.
           if is-valid and not is-stop display "valid".
           move 100 to grade.
           if passing and perfect display "perfect pass".
           move 59 to grade.
           if not passing display "failing".
           move "ab" to right-text.
           display "[" right-text "]".
           move 0 to blank-zero.
           display "[" blank-zero "]".
           move 42 to blank-zero.
           display "[" blank-zero "]".
           display stars.
           display group-value.
           display "sync size " function length(sync-group).
           stop run.
