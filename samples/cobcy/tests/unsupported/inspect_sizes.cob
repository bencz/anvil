      * expect: INSPECT REPLACING: the BY operand is 1 characters long, the operand it replaces 2
      * INSPECT REPLACING pairs operands of one size.
       identification division.
       program-id. inspect-sizes.
       data division.
       working-storage section.
       01 text-item pic x(6) value "ABABAB".
       procedure division.
           inspect text-item replacing all "AB" by "X".
           stop run.
