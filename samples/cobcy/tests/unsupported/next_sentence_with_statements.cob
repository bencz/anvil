      * expect: NEXT SENTENCE is a branch of its own: no statement goes with it
      * COBOL-85 makes NEXT SENTENCE the whole branch of IF, ELSE or a
      * SEARCH WHEN: a statement after it in the branch is an error.
       identification division.
       program-id. next-sentence-with-statements.
       data division.
       working-storage section.
       01 a pic 9 value 1.
       procedure division.
           if a = 1
               next sentence
               display "after next sentence"
           end-if.
           stop run.
