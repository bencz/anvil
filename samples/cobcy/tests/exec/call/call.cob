        identification division.
            program-id. call-test.
        environment division.
        data division.
        working-storage section.
            01 counter  picture 9(4) value is 21.
            01 word     picture x(5) value is "quiet".
            01 copied   picture x(5) value is "still".
            01 total    picture s9(9) usage comp-5 value is 90.
            01 status-code picture s9(4) value is 0.
        procedure division.
            call "helper_twice" using by reference counter.
            display "twice:", counter.
            call "helper_shout" using word.
            display "shouted:", word.
            call "helper_shout" using by content copied.
            display "by content:", copied.
            call "helper_twice" using by content counter.
            display "unchanged:", counter.
            call "helper_add" using total by value 5 returning status-code.
            display "added:", total, " returned:", status-code.
            call "helper_add" using total by value 20.
            display "added:", total, " return-code:", return-code.
            move 0 to return-code.
            stop run.
