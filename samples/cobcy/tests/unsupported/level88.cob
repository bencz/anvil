      * expect: level 88 items are not supported
        identification division.
            program-id. level-eighty-eight.
        environment division.
        data division.
        working-storage section.
        01 answer picture x.
        88 answer-yes value is "y".
        procedure division.
            display answer.
            stop run.
