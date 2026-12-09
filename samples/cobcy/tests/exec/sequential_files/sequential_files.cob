      * Record sequential files: fixed-length records (a shorter record
      * description padded with spaces), variable-length records (RECORD
      * VARYING DEPENDING ON), binary and packed fields that round-trip,
      * READ INTO and WRITE FROM, REWRITE, EXTEND, OPTIONAL, and the FILE
      * STATUS codes of the standard (00, 04, 05, 10, 35, 41, 42, 46, 48).
       identification division.
       program-id. sequential-files.
       environment division.
       input-output section.
       file-control.
           select fixed-file assign to "fixed.dat"
               file status is fixed-status.
           select var-file assign to "var.dat"
               organization is sequential
               file status is var-status.
           select optional maybe-file assign to "absent.dat"
               file status is maybe-status.
           select missing-file assign to "missing.dat"
               file status is missing-status.
       data division.
       file section.
       fd fixed-file.
       01 fixed-record.
           05 f-name pic x(6).
           05 f-count pic s9(4) comp.
           05 f-amount pic s9(5)v99 comp-3.
       01 short-record pic x(4).
       fd var-file
           record is varying in size from 1 to 20 characters
               depending on var-length.
       01 var-record pic x(20).
       fd maybe-file.
       01 maybe-record pic x(10).
       fd missing-file.
       01 missing-record pic x(10).
       working-storage section.
       01 fixed-status pic xx.
       01 var-status pic xx.
       01 maybe-status pic xx.
       01 missing-status pic xx.
       01 var-length pic 99.
       01 copy-area.
           05 c-name pic x(6).
           05 c-count pic s9(4) comp.
           05 c-amount pic s9(5)v99 comp-3.
       01 shown pic -(5)9.99.
       procedure division.
           open output fixed-file.
           move "first" to f-name.
           move -12 to f-count.
           move 123.45 to f-amount.
           write fixed-record.
           write short-record from "abcd".
           display "write " fixed-status.
           move "second" to f-name.
           move 2 to f-count.
           move 0 to f-amount.
           write fixed-record.
           close fixed-file.
           open extend fixed-file.
           move "third" to f-name.
           move 3 to f-count.
           move -0.5 to f-amount.
           write fixed-record.
           close fixed-file.
           display "close " fixed-status.
           close fixed-file.
           display "close again " fixed-status.
           open input fixed-file.
           open input fixed-file.
           display "open again " fixed-status.
           read fixed-file into copy-area.
           move c-amount to shown.
           display c-name " " c-count " " shown " " fixed-status.
           read fixed-file.
           display "[" short-record "]".
           read fixed-file.
           read fixed-file.
           move f-amount to shown.
           display f-name " " f-count " " shown.
           read fixed-file
               at end display "at end " fixed-status
               not at end display "wrong"
           end-read.
           read fixed-file.
           display "read after end " fixed-status.
           write fixed-record.
           display "write on input " fixed-status.
           close fixed-file.
           open i-o fixed-file.
           read fixed-file.
           move "FIRST" to f-name.
           rewrite fixed-record.
           close fixed-file.

           open output var-file.
           move 5 to var-length.
           move "hello, world" to var-record.
           write var-record.
           move 12 to var-length.
           write var-record.
           close var-file.
           open input var-file.
           perform until var-status not = "00"
               move spaces to var-record
               read var-file
                   not at end display var-length " [" var-record "]"
               end-read
           end-perform.
           close var-file.

           open input maybe-file.
           display "optional " maybe-status.
           read maybe-file at end display "optional at end " maybe-status.
           close maybe-file.
           open input missing-file.
           display "missing " missing-status.
           stop run.
