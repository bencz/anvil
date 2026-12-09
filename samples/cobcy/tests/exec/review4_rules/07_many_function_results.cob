      * One statement may hold any number of function results: the
      * program reserves as many result slots as its largest statement
      * needs (40 ABS results as MIN's arguments here).
       identification division.
       program-id. review-many-function-results.
       data division.
       working-storage section.
       01 values-table.
           05 a1 pic s99 value -1.
           05 a2 pic s99 value -2.
           05 a3 pic s99 value -3.
           05 a4 pic s99 value -4.
           05 a5 pic s99 value -5.
           05 a6 pic s99 value -6.
           05 a7 pic s99 value -7.
           05 a8 pic s99 value -8.
           05 a9 pic s99 value -9.
           05 a10 pic s99 value -10.
           05 a11 pic s99 value -11.
           05 a12 pic s99 value -12.
           05 a13 pic s99 value -13.
           05 a14 pic s99 value -14.
           05 a15 pic s99 value -15.
           05 a16 pic s99 value -16.
           05 a17 pic s99 value -17.
           05 a18 pic s99 value -18.
           05 a19 pic s99 value -19.
           05 a20 pic s99 value -20.
           05 a21 pic s99 value -21.
           05 a22 pic s99 value -22.
           05 a23 pic s99 value -23.
           05 a24 pic s99 value -24.
           05 a25 pic s99 value -25.
           05 a26 pic s99 value -26.
           05 a27 pic s99 value -27.
           05 a28 pic s99 value -28.
           05 a29 pic s99 value -29.
           05 a30 pic s99 value -30.
           05 a31 pic s99 value -31.
           05 a32 pic s99 value -32.
           05 a33 pic s99 value -33.
           05 a34 pic s99 value -34.
           05 a35 pic s99 value -35.
           05 a36 pic s99 value -36.
           05 a37 pic s99 value -37.
           05 a38 pic s99 value -38.
           05 a39 pic s99 value -39.
           05 a40 pic s99 value -40.
       01 result-item pic 99.
       procedure division.
           compute result-item = function min (
               function abs (a1)
               function abs (a2)
               function abs (a3)
               function abs (a4)
               function abs (a5)
               function abs (a6)
               function abs (a7)
               function abs (a8)
               function abs (a9)
               function abs (a10)
               function abs (a11)
               function abs (a12)
               function abs (a13)
               function abs (a14)
               function abs (a15)
               function abs (a16)
               function abs (a17)
               function abs (a18)
               function abs (a19)
               function abs (a20)
               function abs (a21)
               function abs (a22)
               function abs (a23)
               function abs (a24)
               function abs (a25)
               function abs (a26)
               function abs (a27)
               function abs (a28)
               function abs (a29)
               function abs (a30)
               function abs (a31)
               function abs (a32)
               function abs (a33)
               function abs (a34)
               function abs (a35)
               function abs (a36)
               function abs (a37)
               function abs (a38)
               function abs (a39)
               function abs (a40)).
           display "min of 40 abs " result-item.
           display "sum " function sum (function abs (a1) function abs (a40)
               function abs (a2) function abs (a39)).
           stop run.
