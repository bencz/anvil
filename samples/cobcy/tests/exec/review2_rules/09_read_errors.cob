      * OPEN of a directory as a sequential file is status 37; a READ
      * the system fails (here /proc/self/mem at offset 0, which is
      * unmapped) is status 30, not the end of the file.
       identification division.
       program-id. review-read-errors.
       environment division.
       input-output section.
       file-control.
           select directory-file assign to "."
               organization is line sequential
               file status is directory-status.
           select memory-file assign to "/proc/self/mem"
               organization is sequential
               file status is memory-status.
       data division.
       file section.
       fd directory-file.
       01 directory-line pic x(10).
       fd memory-file.
       01 memory-record pic x(10).
       working-storage section.
       01 directory-status pic xx.
       01 memory-status pic xx.
       procedure division.
           open input directory-file.
           display "open of a directory " directory-status.
           open input memory-file.
           display "open of the memory " memory-status.
           read memory-file.
           display "read of the memory " memory-status.
           close memory-file.
           stop run.
