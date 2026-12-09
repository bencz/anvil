      * Fixed-point arithmetic: ON SIZE ERROR and NOT ON SIZE ERROR on
      * every arithmetic statement (the receiver unchanged on an error,
      * division by zero included), ROUNDED half away from zero, DIVIDE
      * REMAINDER from the truncated quotient, powers, 18-digit operands
      * whose intermediate results need more digits, CORRESPONDING, GIVING
      * and a sum computed before it is added to its own operand.
       identification division.
       program-id. arithmetic-rules.
       data division.
       working-storage section.
       01 small pic 99.
       01 money pic s9(3)v99.
       01 q pic 99.
       01 r pic 99.
       01 big-a pic 9(18) value 999999999999999999.
       01 big-b pic 9(18) value 2.
       01 result18 pic 9(18).
       01 res pic s9(4)v9(4).
       01 grp-a.
           05 alpha pic 99 value 10.
           05 beta pic 99 value 20.
           05 gamma pic x(2) value "xx".
       01 grp-b.
           05 beta pic 99 value 1.
           05 alpha pic 99 value 2.
           05 delta pic 99 value 3.
       procedure division.
           move 95 to small.
           add 10 to small
               on size error display "add size error " small
               not on size error display "wrong"
           end-add.
           add 1 to small
               on size error display "wrong"
               not on size error display "add ok " small
           end-add.
           multiply 50 by small
               on size error display "multiply size error"
           end-multiply.
           divide 0 into small
               on size error display "divide by zero"
           end-divide.
           compute small = 10 ** 3
               on size error display "compute size error " small
           end-compute.
           compute small = 2 ** 5.
           display "power " small.
           compute res = 2 ** -2.
           display res.
           compute res rounded = 2 / 3.
           display res.
           compute res = 2 / 3.
           display res.
           compute res rounded = -2 / 3.
           display res.
           compute money rounded = 1.005 * 1.
           display money.
           compute money rounded = -1.005.
           display money.
           compute money = 1.009.
           display money.
           divide 17 by 5 giving q remainder r.
           display "q " q " r " r.
           divide 17 by 5 giving q rounded remainder r.
           display "q " q " r " r.
           divide 17.5 by 4 giving q remainder money.
           display "q " q " money " money.
           multiply big-a by big-b giving result18
               on size error display "18-digit size error"
           end-multiply.
           compute result18 = big-a * big-b / 4.
           display "big " result18.
           compute result18 = big-a / 3.
           display "big " result18.
           add big-a 1 giving result18
               on size error display "add 18 size error"
           end-add.
           add corresponding grp-b to grp-a.
           display grp-a.
           subtract corr grp-b from grp-a.
           display grp-a.
           add 1 2 3 to 4 giving q r.
           display "giving " q r.
           move 5 to small.
           move 2 to r.
           add small to small r.
           display small r.
           compute small rounded = 2.5.
           compute q rounded = 3.5.
           display "rounded " small " " q.
           compute res = (1 + 2) * 3 - 4 / 2.
           display res.
           compute res = - (2 + 3) * 2.
           display res.
           stop run.
