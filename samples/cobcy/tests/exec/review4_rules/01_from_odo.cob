      * The FROM of WRITE and RELEASE moves to the record as a MOVE
      * does: a record holding its OCCURS DEPENDING ON object receives
      * at its maximum length, then has the length its object gives.
       identification division.
       program-id. review-from-odo.
       environment division.
       input-output section.
       file-control.
           select odo-file assign to "odo.txt"
               organization is line sequential.
           select odo-sort assign to "odowork".
       data division.
       file section.
       fd odo-file.
       01 odo-record.
           05 n pic 99.
           05 t pic x occurs 1 to 20 depending on n.
       sd odo-sort.
       01 sort-record.
           05 sn pic 99.
           05 st pic x occurs 1 to 20 depending on sn.
       working-storage section.
       01 ws-record.
           05 wn pic 99 value 5.
           05 wt pic x(20) value all "A".
       01 done-flag pic x value "n".
       procedure division.
           open output odo-file.
           move 1 to n.
           write odo-record from ws-record.
           close odo-file.
           sort odo-sort on ascending key sn
               input procedure is fill-sort
               output procedure is show-sort.
           stop run.
       fill-sort.
           move 1 to sn.
           move 3 to wn.
           release sort-record from ws-record.
       show-sort.
           perform until done-flag = "y"
               return odo-sort
                   at end move "y" to done-flag
                   not at end display "returned [" sort-record "]"
               end-return
           end-perform.
