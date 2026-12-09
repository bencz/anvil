      * USE procedures for the open modes (chosen by the mode the file is
      * open in, or for OPEN the mode it opens in), CLOSE REEL (status 07,
      * the file stays open) and CLOSE WITH LOCK (a later OPEN gets 38).
       identification division.
       program-id. declarative-modes.
       environment division.
       input-output section.
       file-control.
           select in-file assign to "absent.dat"
               file status is in-status.
           select out-file assign to "out.dat"
               file status is out-status.
       data division.
       file section.
       fd in-file.
       01 in-record pic x(3).
       fd out-file.
       01 out-record pic x(3).
       working-storage section.
       01 in-status pic xx.
       01 out-status pic xx.
       procedure division.
       declaratives.
       input-errors section.
           use after error procedure on input.
       input-report.
           display "input error " in-status.
       output-errors section.
           use after error procedure on output.
       output-report.
           display "output error " out-status.
       end declaratives.
       main-logic section.
       begin.
           open input in-file.
           open output out-file.
           open output out-file.
           close out-file reel.
           display "reel " out-status.
           write out-record from "abc".
           close out-file with lock.
           open output out-file.
           stop run.
