        identification division.
            program-id. line-read.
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
        01 sum-of-numbers  picture 9(3) value is 0.
        procedure division.
            open input log-file.
        next-line.
            read log-file at end go to finished.
            add log-number to sum-of-numbers.
            display "read [", log-text, "] number", log-number.
            go to next-line.
        finished.
            close log-file.
            display "sum of numbers:", sum-of-numbers.
            stop run.
