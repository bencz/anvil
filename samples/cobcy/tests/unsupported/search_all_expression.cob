      * expect: an arithmetic expression is compared with a nonnumeric operand
      * A SEARCH ALL key that is alphanumeric compares with an item or literal, not with an expression.
       identification division.
       program-id. search-all-expression.
       data division.
       working-storage section.
       01 n pic 9 value 1.
       01 tab.
           05 entry occurs 3 ascending key k indexed by x.
               10 k pic x.
       procedure division.
           search all entry
               at end display "none"
               when k(x) = n + 1 display "found".
           stop run.
