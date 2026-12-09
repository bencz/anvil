      * expect: the RECORD KEY takes no WITH DUPLICATES: only an ALTERNATE RECORD KEY does
      * COBOL-85 keeps the prime record key unique.
       identification division.
       program-id. prime-key-duplicates.
       environment division.
       input-output section.
       file-control.
           select keyed assign to "keyed.dbf"
               organization is indexed
               record key is key-id with duplicates.
       data division.
       file section.
       fd keyed.
       01 keyed-record.
           05 key-id pic x(4).
       procedure division.
           stop run.
