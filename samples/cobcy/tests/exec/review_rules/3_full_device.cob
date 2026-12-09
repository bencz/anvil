      * A WRITE to a device with no room is status 34 (the record goes
      * out when the buffer is full: a record longer than it).
       identification division.
       program-id. review-full-device.
       environment division.
       input-output section.
       file-control.
           select full-device assign to "/dev/full"
               organization is sequential
               file status is full-status.
       data division.
       file section.
       fd full-device.
       01 full-record pic x(5000).
       working-storage section.
       01 full-status pic xx.
       procedure division.
           open output full-device.
           display "open " full-status.
           move all "x" to full-record.
           write full-record.
           display "write " full-status.
           close full-device.
           display "close " full-status.
           stop run.
