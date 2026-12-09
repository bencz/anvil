      * Arithmetic on PACKED-DECIMAL items of 18 digits at most, which
      * the compiler reads and writes through ANVIL's decimal operations
      * (anvil_build_decimal_to_int and _from_int; the SystemZ family's
      * CVB, CVBG and CVDG): signed and unsigned items, scales, the
      * high-order digits a store drops, a negative value stored into
      * an unsigned item, comparisons and 18-digit values.
       identification division.
       program-id. packed-arithmetic.
       data division.
       working-storage section.
       01 amount pic s9(7)v99 comp-3 value 12345.67.
       01 total pic s9(9)v99 comp-3.
       01 small pic 9(3) comp-3.
       01 counter pic s9(4) comp-3 value -7.
       01 big pic s9(18) comp-3 value -123456789012345678.
       01 other-big pic s9(18) comp-3.
       01 shown pic -(9)9.99.
       01 shown-small pic zz9.
       01 shown-counter pic -(4)9.
       01 shown-big pic -(18)9.
       procedure division.
           compute total = amount * 2.
           move total to shown.
           display "total " shown.
           compute total = total - amount - 0.01.
           move total to shown.
           display "difference " shown.
           compute small = 1234.
           move small to shown-small.
           display "small " shown-small.
           compute small = counter.
           move small to shown-small.
           display "magnitude " shown-small.
           add 1 to counter.
           compute counter = counter * 3.
           move counter to shown-counter.
           display "counter " shown-counter.
           compute other-big = big + 1.
           move other-big to shown-big.
           display "big " shown-big.
           compute other-big = 0 - big.
           move other-big to shown-big.
           display "negated " shown-big.
           if amount > total
               display "amount is larger"
           end-if.
           if big < other-big
               display "big is less"
           end-if.
           display total " " small " " counter.
           stop run.
