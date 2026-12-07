      * Numeric fields written with an edited picture read back their
      * values (de-edited by position: insertion characters skipped, the
      * sign from '-' or CR); a numeric ACCEPT reads its line as a MOVE
      * reads text and fits it to the item (123456 into 999 is 456).
        identification division.
            program-id. numeric-io.
        environment division.
        input-output section.
        file-control.
            select edited-file assign to edited
                organization is line sequential.
        data division.
        file section.
        fd edited-file label record is omitted.
        01 edited-line.
            05 f-hundreds  picture 9900.
            05 f-sep       picture x.
            05 f-minus     picture zz9.99-.
            05 f-credit    picture $$,$$9.99cr.
            05 f-implied   picture 9v99.
        working-storage section.
        01 shown           picture s9(5)v99.
        01 whole           picture 999.
        01 tenths          picture 9v9.
        01 short-text      picture x(3).
        procedure division.
            open output edited-file.
            move 12 to f-hundreds.
            move space to f-sep.
            compute f-minus = 0 - 42.5.
            compute f-credit = 0 - 1234.5.
            move 2.75 to f-implied.
            write edited-line.
            close edited-file.
            move zero to f-hundreds, f-minus, f-credit, f-implied.
            open input edited-file.
            read edited-file at end display "no record".
            close edited-file.
            move f-hundreds to shown.
            display "hundreds:", shown.
            move f-minus to shown.
            display "minus:", shown.
            move f-credit to shown.
            display "credit:", shown.
            move f-implied to shown.
            display "implied:", shown.
            accept whole.
            display "accepted 12.5 into 999:", whole.
            accept tenths.
            display "accepted 1.25 into 9v9:", tenths.
            accept whole.
            display "accepted 123456 into 999:", whole.
            accept short-text.
            display "next line:", short-text.
            stop run.
