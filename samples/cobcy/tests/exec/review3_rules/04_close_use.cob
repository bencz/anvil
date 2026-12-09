      * A CLOSE that fails (here the last buffer written to a full
      * device: 34) runs the USE procedure of the mode the file was open
      * in, though CLOSE has closed it.
       identification division.
       program-id. review-close-use.
       environment division.
       input-output section.
       file-control.
           select full-file assign to "/dev/full"
               organization is sequential
               file status is full-status.
       data division.
       file section.
       fd full-file.
       01 full-record pic x(10).
       working-storage section.
       01 full-status pic xx.
       procedure division.
       declaratives.
       output-errors section.
           use after standard error procedure on output.
       report-error.
           display "USE ON OUTPUT: status " full-status.
       end declaratives.
       main-section section.
       start-here.
           open output full-file.
           write full-record from "SHORT".
           display "write " full-status.
           close full-file.
           display "close " full-status.
           stop run.
