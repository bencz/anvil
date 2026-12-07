        identification division.
            program-id. perform-flow.
        environment division.
        data division.
        working-storage section.
            01 nest-depth    picture 9(3) value is 0.
            01 outer    picture 9(3) value is 0.
            01 inner    picture 9(3) value is 0.
            01 total    picture 9(5) value is 0.
            01 counter  picture 9(3) value is 0.
        procedure division.
        main-line.
            display "nested perform".
            perform level-one.
            display "nest-depth after nesting:", nest-depth.
            perform add-cell varying outer from 1 to 3
                after inner from 1 to 2.
            display "cells visited:", total.
            move 0 to total.
            perform add-cell varying outer from 1 by 1
                until outer > 4 or total > 2.
            display "until with or:", total.
            move 0 to total.
            perform add-cell varying outer from 1 by 1
                until outer > 4 and total > 1.
            display "until with and:", total.
            move 0 to total.
            perform add-cell 0 times.
            perform add-cell 3 times.
            display "three times:", total.
            perform count-up.
            display "counted to", counter.
            perform stopper.
            display "not reached".
        level-one.
            add 1 to nest-depth.
            perform level-two.
        level-two.
            add 10 to nest-depth.
        add-cell.
            add 1 to total.
        count-up.
            add 1 to counter.
            if counter < 5 go to count-up.
        stopper.
            display "stopping".
            stop run.
        after-stop.
            display "falls through after stop".
