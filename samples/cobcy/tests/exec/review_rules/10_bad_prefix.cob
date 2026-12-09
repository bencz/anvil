      * A variable-length record whose length runs past the end of the
      * file (here 4,294,967,295 bytes) is status 30, at once.
       identification division.
       program-id. review-bad-prefix.
       environment division.
       input-output section.
       file-control.
           select raw-file assign to "prefix.dat"
               organization is sequential.
           select varying-file assign to "prefix.dat"
               organization is sequential
               file status is varying-status.
       data division.
       file section.
       fd raw-file.
       01 raw-record pic x(7).
       fd varying-file
           record varying from 1 to 10 depending on varying-length.
       01 varying-record pic x(10).
       working-storage section.
       01 varying-status pic xx.
       01 varying-length pic 9(4).
       procedure division.
           open output raw-file.
           write raw-record from x"FFFFFFFF414243".
           close raw-file.
           open input varying-file.
           read varying-file.
           display "read " varying-status.
           close varying-file.
           stop run.
