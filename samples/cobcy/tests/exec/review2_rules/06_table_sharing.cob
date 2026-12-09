      * A table already open in the run (here through another name of
      * the same file) is not opened again: status 61, and the first
      * file goes on unharmed.
       identification division.
       program-id. review-table-sharing.
       environment division.
       input-output section.
       file-control.
           select first-file assign to "shared.dbf"
               organization is relative
               access mode is sequential
               file status is first-status.
           select second-file assign to "./shared.dbf"
               organization is relative
               access mode is sequential
               file status is second-status.
       data division.
       file section.
       fd first-file.
       01 first-record pic x(4).
       fd second-file.
       01 second-record pic x(4).
       working-storage section.
       01 first-status pic xx.
       01 second-status pic xx.
       procedure division.
           open output first-file.
           write first-record from "AAAA".
           open input second-file.
           display "second open " second-status.
           write first-record from "BBBB".
           close first-file.
           open input second-file.
           display "second open after close " second-status.
           read second-file.
           display "read " second-record " " second-status.
           read second-file.
           display "read " second-record " " second-status.
           close second-file.
           stop run.
