      * OPEN and CLOSE WITH NO REWIND on a file that has no rewinding do
      * their work with status 07.
       identification division.
       program-id. review-no-rewind.
       environment division.
       input-output section.
       file-control.
           select tape-file assign to "tape.dat"
               organization is sequential
               file status is tape-status.
       data division.
       file section.
       fd tape-file.
       01 tape-record pic x(4).
       working-storage section.
       01 tape-status pic xx.
       procedure division.
           open output tape-file with no rewind.
           display "open with no rewind " tape-status.
           write tape-record from "DATA".
           close tape-file with no rewind.
           display "close with no rewind " tape-status.
           open input tape-file.
           read tape-file.
           display "read " tape-record " " tape-status.
           close tape-file.
           stop run.
