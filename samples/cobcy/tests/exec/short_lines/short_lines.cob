        identification division.
            program-id. short-lines.
        environment division.
        input-output section.
        file-control.
            select text-file assign to lines-in
                organization is line sequential.
        data division.
        file section.
        fd text-file label record is omitted.
        01 line-record.
            05 line-number  picture 999.
            05 line-text    picture x(12).
        working-storage section.
        01 lines-read  picture 99 value is 0.
        procedure division.
            open input text-file.
        next-line.
            read text-file at end go to finished.
            add 1 to lines-read.
            display line-number, " [", line-text, "]".
            go to next-line.
        finished.
            close text-file.
            display "lines:", lines-read.
            stop run.
