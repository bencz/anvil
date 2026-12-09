      * expect: RETURNING takes an integer item of at most 9 digits
      * A RETURNING item is the C int result: no decimals.
       identification division.
       program-id. returning-decimal.
       data division.
       linkage section.
       01 result-item pic s9(5)v99.
       procedure division returning result-item.
           goback.
