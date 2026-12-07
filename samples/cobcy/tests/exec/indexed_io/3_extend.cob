        identification division.
            program-id. indexed-extend.
        environment division.
        input-output section.
        file-control.
            select item-file assign to disk
                organization is indexed
                record key is item-key
                access mode is random.
        data division.
        file section.
        fd item-file
            label records are standard
            value of file-id is "items.dbf".
        01 item-record.
            05 item-key    picture 9(4).
            05 item-name   picture x(8).
        procedure division.
            open extend item-file.
            move 2 to item-key.
            move "two" to item-name.
            write item-record.
            move 1 to item-key.
            move "one" to item-name.
            write item-record.
            close item-file.
            display "two records added".
            stop run.
