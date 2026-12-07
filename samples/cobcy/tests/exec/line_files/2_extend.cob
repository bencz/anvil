        identification division.
            program-id. line-extend.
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
        working-storage section.
        01 extra-line.
            05 extra-number  picture 999 value is 3.
            05 extra-sep     picture x value is "-".
            05 extra-text    picture x(12) value is "from extra".
        procedure division.
            open extend log-file.
            move 2 to log-number.
            move ":" to log-sep.
            move "second line" to log-text.
            write log-line.
            write log-line from extra-line.
            close log-file.
            stop run.
