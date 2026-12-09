        identification division.
            program-id. relative-write.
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
            open output stock-file.
            move 1 to stock-key.
            move "bolts" to item-name.
            move 120 to item-count.
            move 0.25 to item-price.
            write stock-record.
            move 2 to stock-key.
            move "nuts" to item-name.
            move 80 to item-count.
            move 0.1 to item-price.
            write stock-record.
            move 3 to stock-key.
            move "washers" to item-name.
            move 1500 to item-count.
            move 0.05 to item-price.
            write stock-record.
            close stock-file.
            display "three records written".
            stop run.
