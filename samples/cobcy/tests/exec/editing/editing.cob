        identification division.
            program-id. editing.
        environment division.
        data division.
        working-storage section.
            01 amount    picture s9(5)v99.
            01 ed-comma  picture zz,zz9.99.
            01 ed-dollar picture $$$,$$9.99.
            01 ed-star   picture **,**9.99.
            01 ed-plus   picture +zz9.
            01 ed-minus  picture -zz9.
            01 ed-float  picture ---9.
            01 ed-cr     picture zz9cr.
            01 ed-db     picture zz9db.
            01 ed-nines  picture 9(3)v99.
            01 ed-slash  picture 99/99/99.
            01 ed-zeros  picture zzzz.
            01 ed-point  picture zz.zz.
            01 small     picture 9(3).
            01 tenths    picture 9v9.
            01 signed-t  picture s9v9.
            01 large     picture 9(7)v99.
            01 cents     picture 9v99.
            01 rate      picture 9v99 value is 0.29.
            01 long-int  picture 9(18) value is 999999999999999999.
            01 ed-lead   picture 0999.
            01 signed-s  picture s999.
            01 text-5    picture x(5).
            01 big-int   picture 9(17) value is 12345678901234567.
            01 fit-v     picture 9(5)v99.
            01 ed-plus-z picture +zzz.
            01 suffixed  picture xx0 value is "ab".
            01 sixteen   picture 9(16) value is 2000000000000000.
        procedure division.
            move 1234.5 to amount.
            perform show-all.
            compute amount = 0 - 42.25.
            perform show-all.
            move zero to amount.
            perform show-all.
            move 123456 to ed-slash.
            display "[", ed-slash, "]".
            move 12345 to small.
            display "fit high digits:", small.
            move 3.99 to tenths.
            display "fit fraction:", tenths.
            compute small = 0 - 7.
            display "unsigned:", small.
            compute signed-t = 0 - 2.75.
            display "signed:", signed-t.
            move 10 to small.
            multiply 3 by small.
            display "multiply by:", small.
            divide 4 into small.
            display "divide into:", small.
            divide 7 by 2 giving tenths.
            display "divide by giving:", tenths.
            divide 2 into 7 giving tenths.
            display "divide into giving:", tenths.
            divide 1 by 3 giving tenths rounded.
            display "rounded:", tenths.
            compute tenths = 17 / 5.
            display "quotient fraction:", tenths.
            compute large = 1234567.13.
            display "large:", large.
            compute cents = 9.999999999999.
            display "cents:", cents.
            compute small = rate * 100.
            display "binary error:", small.
            divide 1 into long-int.
            display "18 digits:", long-int.
            move 5 to ed-lead.
            display "[", ed-lead, "]".
            compute signed-s = 0 - 5.
            move signed-s to text-5.
            display "[", text-5, "]".
            compute cents rounded = 1.005.
            display "rounded 1.005:", cents.
            compute cents rounded = 0.285.
            display "rounded 0.285:", cents.
            move big-int to fit-v.
            display "integer into v:", fit-v.
            move zero to ed-plus-z.
            display "[", ed-plus-z, "]".
            display "[", suffixed, "]".
            move "12345678901234567890" to small.
            display "long text:", small.
            compute sixteen = sixteen / 1.
            display "sixteen digits:", sixteen.
            stop run.
        show-all.
            move amount to ed-comma.
            move amount to ed-dollar.
            move amount to ed-star.
            display "[", ed-comma, "][", ed-dollar, "][", ed-star, "]".
            move amount to ed-plus.
            move amount to ed-minus.
            move amount to ed-float.
            move amount to ed-cr.
            move amount to ed-db.
            display "[", ed-plus, "][", ed-minus, "][", ed-float, "][", ed-cr, "][", ed-db, "]".
            move amount to ed-nines.
            move amount to ed-zeros.
            move amount to ed-point.
            display "[", ed-nines, "][", ed-zeros, "][", ed-point, "]".
