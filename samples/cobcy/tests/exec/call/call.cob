        identification division.
            program-id. call-test.
        environment division.
        data division.
        working-storage section.
            01 counter  picture 9(4) value is 21.
            01 word     picture x(5) value is "quiet".
            01 copied   picture x(5) value is "still".
        procedure division.
            call "helper_twice" using by reference counter.
            display "twice:", counter.
            call "helper_shout" using word.
            display "shouted:", word.
            call "helper_shout" using by content copied.
            display "by content:", copied.
            call "helper_twice" using by content counter.
            display "unchanged:", counter.
            stop run.
