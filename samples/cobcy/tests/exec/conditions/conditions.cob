        identification division.
            program-id. conditions.
        environment division.
        data division.
        working-storage section.
            01 word-a   picture x(5) value is "apple".
            01 word-b   picture x(8) value is "apple".
            01 word-c   picture x(5) value is "berry".
            01 upper-w  picture x(4) value is "ABCD".
            01 lower-w  picture x(4) value is "abcd".
            01 mixed-w  picture x(4) value is "ab1d".
            01 num-a    picture 9(3) value is 7.
            01 num-f    picture 9v99 value is 7.
        procedure division.
            if word-a = word-b display "padded equal"
            else display "padded differ".
            if word-a < word-c display "apple before berry".
            if word-c > "banana" display "berry after banana".
            if word-a is not equal to "apples"
                display "apple is not apples".
            if num-a = num-f display "integer equals float".
            if num-a > 3 and num-a < 10 or num-a = 100
                display "and binds tighter".
            if num-a = 100 or num-a > 3 and num-a < 5
                display "wrong"
            else display "or of ands".
            if upper-w is alphabetic-upper display "upper".
            if lower-w is alphabetic-lower display "lower".
            if mixed-w is alphabetic display "wrong"
            else display "not alphabetic".
            if num-a > 5
                if num-a > 6 display "nested then"
                else display "nested else".
            if num-a = 1 display "one"
            elsif num-a = 7 display "elsif seven"
            else display "other".
            if num-a not < 7 display "not less".
            if num-f >= 7.5 display "wrong" else display "below 7.5".
            if (num-a = 1 or num-a = 7) and num-a = 0 display "wrong"
            else display "parentheses group".
            if num-a = 0 or (num-a = 7 and word-a = "apple")
                display "group on the right".
            stop run.
