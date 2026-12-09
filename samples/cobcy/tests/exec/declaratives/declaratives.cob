      * USE AFTER STANDARD ERROR procedures: an unsuccessful status runs
      * the file's declarative section, then the statement after the
      * failing one; a file with a USE procedure and no FILE STATUS does
      * not end the run.
       identification division.
       program-id. declaratives.
       environment division.
       input-output section.
       file-control.
           select data-file assign to "nothere.dat"
               file status is data-status.
           select other-file assign to "other.dat".
       data division.
       file section.
       fd data-file.
       01 data-record pic x(5).
       fd other-file.
       01 other-record pic x(5).
       working-storage section.
       01 data-status pic xx.
       procedure division.
       declaratives.
       data-error section.
           use after standard error procedure on data-file.
       data-error-report.
           display "use procedure: status " data-status.
       other-error section.
           use after error procedure on other-file.
       other-error-report.
           display "other file error".
       end declaratives.
       main-logic section.
       begin.
           open input data-file.
           display "after open".
           read data-file.
           display "after read".
           open output other-file.
           close other-file.
           close other-file.
           display "done".
           stop run.
