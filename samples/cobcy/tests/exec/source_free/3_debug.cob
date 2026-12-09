      * WITH DEBUGGING MODE compiles the debugging lines (D in column 7).
       identification division.
       program-id. debug-mode.
       environment division.
       configuration section.
       source-computer. any-computer with debugging mode.
       procedure division.
           display "always".
      D    display "debugging line".
           stop run.
