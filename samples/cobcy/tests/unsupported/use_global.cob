      * expect: USE GLOBAL is not supported: a USE procedure serves only its own program
      * A USE GLOBAL procedure would serve the programs this one contains.
       identification division.
       program-id. use-global.
       environment division.
       input-output section.
       file-control.
           select data-file assign to "data.dat".
       data division.
       file section.
       fd data-file.
       01 data-record pic x.
       procedure division.
       declaratives.
       errors section.
           use global after standard error procedure on data-file.
       report-error.
           display "error".
       end declaratives.
       main-section section.
       start-here.
           stop run.
