      * INSPECT (TALLYING, REPLACING, CONVERTING, BEFORE and AFTER
      * INITIAL), STRING (DELIMITED BY SIZE and by a literal, POINTER, ON
      * OVERFLOW) and UNSTRING (DELIMITED BY [ALL], DELIMITER IN, COUNT
      * IN, TALLYING, ON OVERFLOW).
       identification division.
       program-id. string-handling.
       data division.
       working-storage section.
       01 text-a pic x(30) value "the quick brown fox jumps".
       01 count1 pic 99 value 0.
       01 count2 pic 99 value 0.
       01 count3 pic 99 value 0.
       01 target pic x(30).
       01 ptr pic 99.
       01 part1 pic x(10).
       01 part2 pic x(10).
       01 part3 pic x(10).
       01 delim1 pic x.
       01 count-a pic 99.
       01 csv pic x(20) value "alpha,beta,,gamma".
       01 nfields pic 99 value 0.
       procedure division.
           inspect text-a tallying count1 for all "o".
           inspect text-a tallying count2 for leading "t".
           inspect text-a tallying count3 for characters before initial "q".
           display count1 count2 count3.
           inspect text-a replacing all "o" by "0".
           inspect text-a replacing first "u" by "U" after initial "the".
           inspect text-a converting "abc" to "ABC".
           display "[" text-a "]".
           inspect text-a replacing characters by "*" before initial " ".
           display text-a(1:10).
           move spaces to target.
           move 1 to ptr.
           string "abc" delimited by size
                  "de f" delimited by " "
                  "ghi" delimited by size
                  into target with pointer ptr.
           display target(1:10) "|" ptr.
           move spaces to part1.
           string "12345678901" delimited by size into part1
               on overflow display "overflow " part1
           end-string.
           unstring csv delimited by "," into part1 part2 part3
               on overflow display "more fields"
           end-unstring.
           display part1 "|" part2 "|" part3 "|".
           unstring csv delimited by all ","
               into part1 delimiter in delim1 count in count-a
                    part2 part3
               tallying in nfields
               on overflow display "unstring overflow"
               not on overflow display "unstring ok"
           end-unstring.
           display part1 "|" part2 "|" part3 "|" delim1 count-a nfields.
           stop run.
