      * expect: unexpected character '@'
      * Characters no token starts with are each reported and passed,
      * however many follow one another.
       identification division.
       program-id. unexpected-characters.
       procedure division.
           display "before" @@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@.
           stop run.
