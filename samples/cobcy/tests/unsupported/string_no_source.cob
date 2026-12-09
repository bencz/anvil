      * expect: STRING takes at least one sending operand
      * STRING needs a sending operand before INTO.
       identification division.
       program-id. string-no-source.
       data division.
       working-storage section.
       01 target-item pic x(6).
       procedure division.
           string into target-item.
           stop run.
