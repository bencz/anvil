      * COMP-1 initial values encoded from the literal's double
      * straight into hexadecimal floating point: 0.4 is X'40666666'
      * and 566.4 X'43236666' (through IEEE single precision first
      * they would end in 7: comp1_value.hfp).
       identification division.
       program-id. comp1-value.
       data division.
       working-storage section.
       01 tenths comp-1 value 0.4.
       01 rate comp-1 value 566.4.
       procedure division.
           display tenths " " rate.
           stop run.
