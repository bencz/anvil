        identification division.
            program-id. not-open.
        environment division.
        input-output section.
        file-control.
            select data-file assign to missing-data.
        data division.
        file section.
        fd data-file label record is omitted.
        01 data-record.
            05 data-text picture x(10).
        procedure division.
            display "reading a file that was never opened".
            read data-file at end display "end".
            display "not reached".
            stop run.
