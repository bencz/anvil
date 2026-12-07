        identification division.
            program-id. moves.
        environment division.
        data division.
        working-storage section.
            01 num-src   picture 9(4) value is 42.
            01 flt-src   picture 99v99 value is 12.5.
            01 alnum     picture x(8).
            01 short-x   picture x(3).
            01 num-dst   picture 9(4).
            01 flt-dst   picture 9(3)v9.
        procedure division.
            move num-src to alnum.
            display "[", alnum, "]".
            move flt-src to alnum.
            display "[", alnum, "]".
            move "abcdef" to short-x.
            display "[", short-x, "]".
            move "  123" to num-dst.
            display "[", num-dst, "]".
            move "45.67" to flt-dst.
            display "[", flt-dst, "]".
            move flt-src to num-dst.
            display "[", num-dst, "]".
            move num-src to flt-dst.
            display "[", flt-dst, "]".
            move zero to alnum.
            display "[", alnum, "]".
            move spaces to num-dst.
            display "[", num-dst, "]".
            move "xyz" to alnum, short-x.
            display "[", alnum, "][", short-x, "]".
            move 7 to num-dst, flt-dst.
            display "[", num-dst, "][", flt-dst, "]".
            stop run.
