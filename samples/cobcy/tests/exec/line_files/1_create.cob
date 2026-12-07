        identification division.
            program-id. line-create.
        environment division.
        input-output section.
        file-control.
            select log-file assign to journal
                organization is line sequential.
        data division.
        file section.
        fd log-file label record is omitted.
        01 log-line.
            05 log-number  picture 999.
            05 log-sep     picture x.
            05 log-text    picture x(12).
        procedure division.
            open output log-file.
            move 1 to log-number.
            move ":" to log-sep.
            move "first line" to log-text.
            write log-line.
            close log-file.
            stop run.
