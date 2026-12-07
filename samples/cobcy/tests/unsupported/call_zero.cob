      * expect: ZERO and SPACE can only be passed BY CONTENT
        identification division.
            program-id. call-zero.
        environment division.
        data division.
        procedure division.
            call "external_routine" using by reference zero.
            stop run.
