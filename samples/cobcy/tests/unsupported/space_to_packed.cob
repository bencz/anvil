      * expect: a figurative constant other than ZERO cannot be moved to the numeric item 'amount' of usage PACKED-DECIMAL
      * SPACE is alphanumeric: a packed item has no place for its characters.
       identification division.
       program-id. space-to-packed.
       data division.
       working-storage section.
       01 amount pic 9(5) packed-decimal.
       procedure division.
           move space to amount.
           stop run.
