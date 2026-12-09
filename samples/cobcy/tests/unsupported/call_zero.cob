      * expect: a literal is passed BY CONTENT or BY VALUE, not BY REFERENCE
        identification division.
            program-id. call-zero.
        environment division.
        data division.
        procedure division.
            call "external_routine" using by reference zero.
            stop run.
