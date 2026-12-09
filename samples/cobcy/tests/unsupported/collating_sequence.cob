      * expect: PROGRAM COLLATING SEQUENCE is not supported
      * Only the native collating sequence is supported.
       identification division.
       program-id. collating-sequence.
       environment division.
       configuration section.
       object-computer. x86 program collating sequence is native.
       data division.
       working-storage section.
       01 x pic x.
       procedure division.
           stop run.
