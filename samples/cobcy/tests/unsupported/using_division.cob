      * expect: PROCEDURE DIVISION USING is not supported
        identification division.
            program-id. using-division.
        environment division.
        data division.
        linkage section.
        01 parameter-x picture 9(4).
        procedure division using by reference parameter-x.
            display parameter-x.
            stop run.
