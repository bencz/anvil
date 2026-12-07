        identification division.
            program-id. indexed-check.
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
            move 1 to item-key.
            perform show-item.
            move 2 to item-key.
            perform show-item.
            move 3 to item-key.
            perform show-item.
            move 4 to item-key.
            perform show-item.
            close item-file.
            stop run.
        show-item.
            read item-file at end display "no key", item-key.
            display item-key, " [", item-name, "]".
