      * DECIMAL-POINT IS COMMA and another currency sign: in pictures and
      * numeric literals the comma is the decimal point and the period the
      * grouping insertion.
       identification division.
       program-id. decimal-comma.
       environment division.
       configuration section.
       special-names.
           decimal-point is comma
           currency sign is "#".
       data division.
       working-storage section.
       01 amount pic ##.###.##9,99.
       01 value-n pic 9(5)v99 value 1234,5.
       procedure division.
           move value-n to amount.
           display "[" amount "]".
           display value-n.
           compute value-n = 2,5 * 3.
           display value-n.
           stop run.
