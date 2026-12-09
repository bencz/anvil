      * Relation, class and sign conditions, condition names, abbreviated
      * combined relations, NOT and nested parentheses; alphanumeric
      * comparisons padded with spaces, a numeric integer compared with an
      * alphanumeric operand as its digits, group comparisons and
      * figurative constants.
       identification division.
       program-id. condition-forms.
       environment division.
       configuration section.
       special-names.
           class vowel is "a" "e" "i" "o" "u"
           class digit-or-dash is "0" thru "9" "-".
       data division.
       working-storage section.
       01 a pic 99 value 5.
       01 b pic 99 value 10.
       01 c pic 99 value 15.
       01 text-x pic x(5) value "abc".
       01 text-y pic x(3) value "abc".
       01 numeric-text pic x(4) value "1234".
       01 mixed-text pic x(4) value "12a4".
       01 lower-text pic x(5) value "abc d".
       01 upper-text pic x(3) value "ABC".
       01 signed-n pic s99 value -3.
       01 zero-n pic 99 value 0.
       01 grp.
           05 g1 pic x(2) value "ab".
           05 g2 pic 99 value 12.
       01 num-display pic 9(3) value 42.
       01 vowels pic x(3) value "aei".
       01 phone pic x(8) value "555-1234".
       procedure division.
           if a = 5 or 6 display "1 abbreviated or" end-if.
           if a > 1 and < 10 display "2 abbreviated and" end-if.
           if a = 1 or 2 or 3 display "3 wrong" else display "3 false" end-if.
           if a > 1 and not = 5 display "4 wrong" else display "4 false" end-if.
           if not a = 1 display "5 not" end-if.
           if (a = 5 or b = 1) and (c = 15 and (b = 10 or a = 0))
               display "6 nested"
           end-if.
           if ((a = 1)) or (((b = 10))) display "7 parentheses" end-if.
           if text-x = text-y display "8 padded equal" end-if.
           if text-x > "abb" display "9 greater" end-if.
           if numeric-text is numeric and mixed-text is not numeric
               display "10 numeric class"
           end-if.
           if lower-text alphabetic-lower and upper-text alphabetic-upper
              and upper-text is alphabetic and num-display is numeric
               display "11 alphabetic classes"
           end-if.
           if vowels is vowel and text-x is not vowel
               display "12 user class"
           end-if.
           if phone is digit-or-dash display "12 user range" end-if.
           if signed-n is negative and zero-n is zero and a positive
              and signed-n is not positive
               display "13 signs"
           end-if.
           if a + b > c - 1 display "14 expressions" end-if.
           if num-display = "042" display "15 digits as text" end-if.
           if grp = "ab12" display "16 group" end-if.
           if text-x = spaces display "17 wrong" end-if.
           if text-x not = spaces and zero-n = zero and a not = zeros
               display "17 figurative"
           end-if.
           if a not < 5 display "18 not less" end-if.
           if a is greater than or equal to 5
              and not a is less than or equal to 4
               display "19 long forms"
           end-if.
           if a equal 5 and b greater c or c less b
               display "20 wrong"
           else
               display "20 and before or"
           end-if.
           stop run.
