        identification division.
            program-id. arithmetic.
        environment division.
        data division.
        working-storage section.
            01 int-a     picture s9(5) value is 17.
            01 int-b     picture 9(5) value is 5.
            01 zero-div  picture 9 value is 0.
            01 result    picture s9(5).
            01 money     picture 9(3)v99.
            01 rate      picture 9v999 value is 0.125.
            01 big       picture 9(18) value is 999999999999.
            01 totals.
                05 count-t   picture 9(3) value is 12.
                05 name-t    picture x(4) value is "abcd".
                05 amount-t  picture 9(3)v9 value is 5.5.
        procedure division.
            compute result = int-a + int-b * 2.
            display "precedence:", result.
            compute result = (int-a + int-b) * 2.
            display "parentheses:", result.
            compute result = int-a / int-b.
            display "integer division:", result.
            compute money = int-a / int-b.
            display "integer quotient:", money.
            compute money rounded = int-a / int-b.
            display "rounded quotient:", money.
            compute money = 10.0 / 3.0.
            display "float quotient:", money.
            compute result = - int-a.
            display "unary minus:", result.
            compute result rounded = (0 - int-a) / int-b.
            display "rounded negative:", result.
            move 5 to result.
            compute result = int-a / zero-div.
            display "after division by zero:", result.
            divide int-a by int-b giving result rounded.
            display "divide rounded:", result.
            divide int-a by zero-div giving result
                on size error display "size error".
            divide int-a by int-b giving result
                on size error display "wrong".
            display "divided:", result.
            add rate to money.
            display "float add:", money.
            multiply 1000 by big.
            display "big:", big.
            subtract 1 from int-b giving result.
            display "giving:", result.
            initialize totals.
            display "[", totals, "]".
            stop run.
