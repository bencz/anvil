      * EVALUATE: a value subject with values, ranges (THRU), several WHEN
      * lines sharing statements and WHEN OTHER; TRUE and FALSE subjects;
      * subjects joined by ALSO with ANY, conditions and ranges; NOT; an
      * arithmetic expression; conditions as subjects.
       identification division.
       program-id. evaluate-forms.
       data division.
       working-storage section.
       01 n pic 99 value 7.
       01 letter pic x value "b".
       01 flag pic x value "y".
           88 flag-on value "y".
       procedure division.
           perform varying n from 1 by 3 until n > 13
               evaluate n
                   when 1
                       display "one"
                   when 2 thru 5
                       display "two to five"
                   when 7
                   when 10
                       display "seven or ten"
                   when other
                       display "other " n
               end-evaluate
           end-perform.
           evaluate true
               when n > 100 display "big"
               when flag-on display "flag on"
               when other display "none"
           end-evaluate.
           evaluate letter also flag-on also n
               when "a" also any also any
                   display "letter a"
               when "b" also false also any
                   display "b and off"
               when "b" also true also 10 thru 20
                   display "b, on, teen"
               when other
                   display "no match"
           end-evaluate.
           evaluate false
               when n < 5 display "n not below 5"
           end-evaluate.
           evaluate letter
               when not "a" display "not a"
           end-evaluate.
           evaluate n + 4
               when 20 display "expression 20"
           end-evaluate.
           evaluate n = 16 also letter = "b"
               when true also true display "both true"
           end-evaluate.
           stop run.
