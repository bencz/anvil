      * OPEN OUTPUT where no file can be made (a missing directory) is
      * status 37 for a sequential file and for a relative one alike.
       identification division.
       program-id. review-open-output-denied.
       environment division.
       input-output section.
       file-control.
           select plain-file assign to "no-such-directory/plain.dat"
               organization is sequential
               file status is plain-status.
           select table-file assign to "no-such-directory/table.dbf"
               organization is relative
               file status is table-status.
       data division.
       file section.
       fd plain-file.
       01 plain-record pic x.
       fd table-file.
       01 table-record pic x.
       working-storage section.
       01 plain-status pic xx.
       01 table-status pic xx.
       procedure division.
           open output plain-file.
           open output table-file.
           display "sequential " plain-status " relative " table-status.
           stop run.
