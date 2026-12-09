      * Function arguments at the ends of the 64-bit range: a window
      * whose end passes 9999 gives 0; CHAR takes its ordinal modulo
      * 256.
       identification division.
       program-id. review-argument-ranges.
       data division.
       working-storage section.
       01 result-value pic 9(8).
       01 ordinal pic 9(3).
       procedure division.
           compute result-value =
               function date-to-yyyymmdd (991231, 2 ** 63 - 1).
           display "date-to-yyyymmdd, a huge window " result-value.
           compute result-value =
               function date-to-yyyymmdd (991231, 50, 2000).
           display "date-to-yyyymmdd, window 50 from 2000 " result-value.
           compute ordinal = function ord (function char (- (2 ** 63))).
           display "char of the least 64-bit integer, its ordinal "
               ordinal.
           stop run.
