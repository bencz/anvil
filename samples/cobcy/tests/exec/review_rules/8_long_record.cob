      * A relative file is a table: a record longer than a table's
      * record (65,535 bytes) ends the program at OPEN.
       identification division.
       program-id. review-long-record.
       environment division.
       input-output section.
       file-control.
           select long-file assign to "long.dbf"
               organization is relative
               access mode is sequential.
       data division.
       file section.
       fd long-file.
       01 long-record.
           05 first-part pic x(40000).
           05 second-part pic x(40000).
       procedure division.
           display "before open".
           open output long-file.
           display "after open".
           close long-file.
           stop run.
