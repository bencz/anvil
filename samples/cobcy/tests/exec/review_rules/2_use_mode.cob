      * A USE procedure for the files open INPUT handles their errors
      * only: with no FILE STATUS, OPEN I-O of a file that does not
      * exist ends the run.
       identification division.
       program-id. review-use-mode.
       environment division.
       input-output section.
       file-control.
           select missing assign to "missing.dat"
               organization is sequential.
       data division.
       file section.
       fd missing.
       01 missing-record pic x(10).
       procedure division.
       declaratives.
       input-errors section.
           use after standard error procedure on input.
       input-error.
           display "input error".
       end declaratives.
       main section.
       start-here.
           open input missing.
           display "after open input".
           open i-o missing.
           display "not reached".
           stop run.
