      * REPLACE ALSO pushes a set on the stack of active sets, REPLACE
      * LAST OFF pops the newest, REPLACE OFF ends them all, and a
      * REPLACE without ALSO replaces the whole stack (ISO 2002).
       identification division.
       program-id. review-replace-stack.
       data division.
       working-storage section.
       01 first-item pic x(5) value "one".
       01 second-item pic x(5) value "two".
       01 third-item pic x(5) value "three".
       procedure division.
           replace ==:A:== by ==first-item==.
           display "set 1: " :A:.
           replace also ==:B:== by ==second-item==
                        ==:A:== by ==third-item==.
           display "sets 1 and 2: " :A: " " :B:.
           replace last off.
           display "set 1 again: " :A:.
           replace also ==:B:== by ==third-item==.
           replace ==:B:== by ==first-item==.
           display "a new stack: " :B:.
           replace also ==:A:== by ==second-item==.
           replace off.
           replace ==:C:== by ==display "after OFF"==.
           :C:.
           stop run.
