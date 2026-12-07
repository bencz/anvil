        identification division.
            program-id. relative-partial.
        environment division.
        input-output section.
        file-control.
            select part-file assign to disk
                organization is relative.
        data division.
        file section.
        fd part-file
            label records are standard
            value of file-id is "parts.dbf".
        01 part-record.
            05 part-name   picture x(10).
            05 part-count  picture 9(4).
            05 part-price  picture 9(3)v99.
        procedure division.
            open output part-file.
            move 120 to part-count.
            move 2.5 to part-price.
            write part-record.
            close part-file.
            move "changed" to part-name.
            move 0 to part-count, part-price.
            open input part-file.
            read part-file at end display "no record".
            display "[", part-name, "] count", part-count, " price", part-price.
            read part-file at end display "only one record".
            close part-file.
            stop run.
