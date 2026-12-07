      * expect: REWRITE of the sequential file 'text-file' is not supported
        identification division.
            program-id. rewrite-sequential.
        environment division.
        input-output section.
        file-control.
            select text-file assign to data-in.
        data division.
        file section.
        fd text-file label record is omitted.
        01 text-record.
            05 text-line picture x(10).
        procedure division.
            open i-o text-file.
            read text-file at end display "empty".
            move "changed" to text-line.
            rewrite text-record.
            close text-file.
            stop run.
