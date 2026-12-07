      * expect: CALL "sub-prog": an external name is a C identifier
      * CALL names an external C function: a '-' cannot stand in it.
       identification division.
       program-id. call-hyphen.
       data division.
       procedure division.
           call "sub-prog".
           stop run.
