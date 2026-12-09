      * expect: program name 'a_b' makes the symbol 'a_b', as 'a-b' does
      * Outermost programs are external symbols: A-B and A_B make one.
       identification division.
       program-id. a-b.
       procedure division.
           goback.
       end program a-b.
       identification division.
       program-id. a_b.
       procedure division.
           goback.
       end program a_b.
