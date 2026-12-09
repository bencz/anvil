      * SORT with USING and GIVING on two keys (ascending and descending;
      * equal keys keep their input order), SORT with an INPUT PROCEDURE
      * (RELEASE) and an OUTPUT PROCEDURE (RETURN), and MERGE.
       identification division.
       program-id. sort-merge.
       environment division.
       input-output section.
       file-control.
           select in-file assign to "in.dat"
               organization is line sequential.
           select out-file assign to "out.dat"
               organization is line sequential.
           select sort-work assign to "sortwork".
           select merge-a assign to "a.dat"
               organization is line sequential.
           select merge-b assign to "b.dat"
               organization is line sequential.
           select merged assign to "merged.dat"
               organization is line sequential.
       data division.
       file section.
       fd in-file.
       01 in-rec pic x(12).
       fd out-file.
       01 out-rec pic x(12).
       sd sort-work.
       01 sort-rec.
           05 s-dept pic x(3).
           05 s-salary pic 9(5).
           05 s-name pic x(4).
       fd merge-a.
       01 a-rec pic x(12).
       fd merge-b.
       01 b-rec pic x(12).
       fd merged.
       01 merged-rec pic x(12).
       working-storage section.
       01 eof pic x value "n".
       procedure division.
       main-logic section.
       begin.
           sort sort-work
               on ascending key s-dept
               on descending key s-salary
               using in-file giving out-file.
           sort sort-work on ascending key s-name
               input procedure is make-records
               output procedure is show-records.
           merge sort-work on ascending key s-dept
               using merge-a merge-b giving merged.
           stop run.
       make-records section.
       make-first.
           move "XXX00001zed " to sort-rec.
           release sort-rec.
           move "YYY00002amy " to sort-rec.
           release sort-rec.
           release sort-rec from "ZZZ00003bob ".
       show-records section.
       show-all.
           perform until eof = "y"
               return sort-work
                   at end move "y" to eof
                   not at end display "returned " sort-rec
               end-return
           end-perform.
