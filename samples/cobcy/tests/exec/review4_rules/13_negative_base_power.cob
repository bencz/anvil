      * A negative floating-point base to an integer power past 1024:
      * the sign by the exponent's parity (-1 ** 1025 is -1, ** 2000
      * is 1), an infinite result a size error, a vanishing one 0.
       identification division.
       program-id. review-negative-base-power.
       data division.
       working-storage section.
       01 minus-one comp-2 value -1.
       01 minus-two comp-2 value -2.
       01 minus-half comp-2 value -0.5.
       01 odd-power comp-2 value 1025.
       01 even-power comp-2 value 2000.
       01 result-item pic s9(3)v9(3) sign leading separate.
       procedure division.
           compute result-item = minus-one ** odd-power.
           display "-1 ** 1025 " result-item.
           compute result-item = minus-one ** even-power.
           display "-1 ** 2000 " result-item.
           compute result-item = minus-half ** even-power.
           display "-0.5 ** 2000 " result-item.
           move 7 to result-item.
           compute result-item = minus-two ** odd-power
               on size error display "-2 ** 1025: size error"
           end-compute.
           display "unchanged " result-item.
           stop run.
