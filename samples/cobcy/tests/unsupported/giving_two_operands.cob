      * expect: GIVING stores one result: one operand goes before it
      * ADD a TO b c GIVING d has no single result to store in d.
       identification division.
       program-id. giving-two-operands.
       data division.
       working-storage section.
       01  first-item   pic 9(4) value 1.
       01  second-item  pic 9(4) value 2.
       01  total        pic 9(4).
       procedure division.
           add 1 to first-item, second-item giving total.
           stop run.
