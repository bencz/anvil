      * An EVALUATE subject is evaluated once: FUNCTION RANDOM gives one
      * value, which every WHEN (and both ends of THRU) compare with.
       identification division.
       program-id. review-evaluate-once.
       data division.
       working-storage section.
       01 first-value comp-2.
       01 second-value comp-2.
       01 seed comp-2.
       procedure division.
           compute seed = function random (7).
           compute first-value = function random.
           compute second-value = function random.
           compute seed = function random (7).
           evaluate function random
               when second-value display "evaluated again"
               when first-value thru first-value display "evaluated once"
               when other display "evaluated for every object"
           end-evaluate.
           compute seed = function random (7).
           evaluate function random * 2
               when second-value * 2 display "evaluated again"
               when first-value * 2 display "expression evaluated once"
               when other display "expression evaluated for every object"
           end-evaluate.
           evaluate function upper-case ("ab")
               when "AB" display "alphanumeric subject"
               when other display "alphanumeric subject differs"
           end-evaluate.
           stop run.
