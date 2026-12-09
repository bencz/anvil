      * With DECIMAL-POINT IS COMMA, NUMVAL and NUMVAL-C read a comma
      * as the decimal point.
       identification division.
       program-id. review-comma.
       environment division.
       configuration section.
       special-names.
           decimal-point is comma.
       data division.
       working-storage section.
       01 text-value pic x(8) value " 12,5".
       01 number-value pic 999v99.
       procedure division.
           compute number-value = function numval(text-value).
           display "numval " number-value.
           compute number-value = function numval("7,25").
           display "numval literal " number-value.
           compute number-value = function numval-c("$3,75", "$").
           display "numval-c " number-value.
           stop run.
