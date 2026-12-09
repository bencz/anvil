      * Intrinsic functions: character functions, numeric conversion,
      * integer and remainder functions, statistics, dates, mathematics.
      * DISPLAY shows an exact numeric result with its minimal digits.
       identification division.
       program-id. functions.
       data division.
       working-storage section.
       01 txt pic x(10) value "Hello".
       01 n pic 99.
       01 money pic s9(5)v99.
       01 money-shown pic -(5)9.99.
       procedure division.
           display function length(txt).
           display "[" function upper-case(txt) "]".
           display function lower-case("ABC").
           display function reverse("abc").
           display function trim("  ab  ") "|".
           display function trim("  ab  " leading) "|".
           display function trim("  ab  " trailing) "|".
           display function numval("  -12.5 ").
           display function numval-c("$1,234.50").
           display function numval("12.50CR").
           display function integer(-2.5).
           display function integer-part(-2.5).
           display function mod(-7 3).
           display function rem(-7 3).
           display function abs(-4.25).
           display function max(3 9 2).
           display function min(3 9 2).
           display function max("b" "c" "a").
           display function ord("A").
           display function char(66).
           display function ord-max(3 9 2).
           display function sum(1 2 3.5).
           display function mean(1 2 3 4).
           display function median(1 5 3).
           display function range(1 5 3).
           display function midrange(1 5 3).
           display function sqrt(16).
           display function factorial(5).
           display function sign(-3).
           display function fraction-part(3.75).
           display function integer-of-date(20000101).
           display function date-of-integer(145732).
           display function day-of-integer(1).
           display function integer-of-day(2000001).
           display function variance(1 2 3 4).
           display function exp10(2).
           display function log10(1000).
           display function length(function current-date).
           display function length(function when-compiled).
           compute n = function max(2 7) * 2.
           display n.
           compute money rounded = function sqrt(2) * 100.
           move money to money-shown.
           display money-shown.
           compute money = function numval("-45.678") + 1.
           move money to money-shown.
           display money-shown.
           move function upper-case("mixed Case") to txt.
           display txt.
           stop run.
