      * OPEN OUTPUT of an indexed file: status 37 when a file it makes
      * cannot be made (held.dbf.ntx is a directory, input/), and then
      * no file changed; status 30 when a file was made but not written
      * (full.dbf.ntx is /dev/full).
       identification division.
       program-id. review-open-output-status.
       environment division.
       input-output section.
       file-control.
           select held-relative assign to "held.dbf"
               organization is relative
               file status is held-status.
           select held-indexed assign to "held.dbf"
               organization is indexed
               record key is held-key
               file status is held-status.
           select full-indexed assign to "full.dbf"
               organization is indexed
               record key is full-key
               file status is full-status.
       data division.
       file section.
       fd held-relative.
       01 relative-record pic x(8).
       fd held-indexed.
       01 indexed-record.
           05 held-key pic x(8).
       fd full-indexed.
       01 full-record.
           05 full-key pic x(8).
       working-storage section.
       01 held-status pic xx.
       01 full-status pic xx.
       procedure division.
           open output held-relative.
           write relative-record from "KEPT".
           close held-relative.
           open output held-indexed.
           display "index that cannot be made: " held-status.
           open input held-relative.
           read held-relative.
           display "the table kept: " held-status " " relative-record.
           close held-relative.
           open output full-indexed.
           display "index made but not written: " full-status.
           stop run.
