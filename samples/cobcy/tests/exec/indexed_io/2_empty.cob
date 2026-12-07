        identification division.
            program-id. indexed-empty.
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
            open input item-file.
            move 5 to item-key.
            read item-file at end display "no key 5".
            close item-file.
            stop run.
