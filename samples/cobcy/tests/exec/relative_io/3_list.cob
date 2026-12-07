        identification division.
            program-id. relative-list.
        environment division.
        input-output section.
        file-control.
            select stock-file assign to disk
                access mode is sequential
                organization is relative.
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
        01 records-read  picture 9(3) value is 0.
        procedure division.
            open input stock-file.
        read-next.
            read stock-file
                at end go to done.
            add 1 to records-read.
            display stock-record.
            go to read-next.
        done.
            close stock-file.
            display "records:", records-read.
            stop run.
