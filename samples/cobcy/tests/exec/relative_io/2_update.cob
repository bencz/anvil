        identification division.
            program-id. relative-update.
        environment division.
        input-output section.
        file-control.
            select stock-file assign to disk
                organization is relative
                relative key is stock-key
                access mode is random.
        data division.
        file section.
        fd stock-file
            label records are standard
            value of file-id is "stock.dbf".
        01 stock-record.
            05 item-name   picture x(10).
            05 item-count  picture 9(4).
            05 item-price  picture 9(3)v99.
        working-storage section.
        01 stock-key  picture 9(4).
        procedure division.
            open i-o stock-file.
            move 2 to stock-key.
            read stock-file
                at end display "record 2 missing".
            display "record 2:", stock-record.
            add 20 to item-count.
            rewrite stock-record.
            move 9 to stock-key.
            read stock-file
                at end display "no record 9".
            close stock-file.
            stop run.
