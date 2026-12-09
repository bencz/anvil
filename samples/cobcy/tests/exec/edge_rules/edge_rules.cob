      * Unsigned COMP-5 items past the signed range, an expression
      * continued on a line starting with '*' in area B, DIVIDE ...
      * REMAINDER whose quotient is its own dividend, GO TO DEPENDING ON
      * a value past the procedures, a LINKAGE record redefining a
      * parameter, and a RETURNING item.
       identification division.
       program-id. edge-rules.
       data division.
       working-storage section.
       01 u2 pic 9(4) comp-5 value 40000.
       01 u4 pic 9(9) comp-5 value 3000000000.
       01 u8 pic 9(18) comp-5.
       01 r pic 9(10).
       01 a pic 99 value 3.
       01 b pic 99 value 4.
       01 x pic 99.
       01 dividend pic 99 value 17.
       01 divisor pic 9 value 5.
       01 rest pic 9.
       01 selector pic 9(10) value 4294967297.
       01 parameter-x pic x(4) value "abcd".
       01 answer pic s9(9) value 0.
       procedure division.
           compute r = u2 + 1.
           display "u2 " r.
           compute r = u4 + 1.
           display "u4 " r.
           compute u8 = 999999999999999999 * 10.
           compute r = u8 / 1000000000.
           display "u8 " r.
           compute u2 = 0 - 5.
           display "u2 magnitude " u2.
           compute x = a
               * b.
           display "area b star " x.
           divide divisor into dividend giving dividend remainder rest.
           display "quotient " dividend " remainder " rest.
           go to first-target second-target depending on selector.
           display "no target".
           call "linkage-view" using parameter-x.
           call "give-answer" returning answer.
           display "answer " answer.
           stop run.
       first-target.
           display "wrong".
           stop run.
       second-target.
           display "wrong".
           stop run.

       identification division.
       program-id. linkage-view.
       data division.
       linkage section.
       01 whole pic x(4).
       01 halves redefines whole.
           05 first-half pic xx.
           05 second-half pic xx.
       procedure division using whole.
           display "halves " first-half " " second-half.
           goback.
       end program linkage-view.

       identification division.
       program-id. give-answer.
       data division.
       linkage section.
       01 result-item pic s9(9) comp-5.
       procedure division returning result-item.
           move -42 to result-item.
           goback.
       end program give-answer.
