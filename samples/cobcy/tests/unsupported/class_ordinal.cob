      * expect: CLASS: the ordinal 0 is not that of a character (1 to 256)
      * A CLASS ordinal names a character of the native set: 1 to 256.
       identification division.
       program-id. class-ordinal.
       environment division.
       configuration section.
       special-names.
           class low-ones is 0 thru 10.
       procedure division.
           stop run.
