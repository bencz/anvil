      * expect: SYMBOLIC CHARACTERS: the ordinal 300 is not that of a character (1 to 256)
      * An ordinal names a character of the native set: 1 to 256.
       identification division.
       program-id. symbolic-ordinal.
       environment division.
       configuration section.
       special-names.
           symbolic characters too-far is 300.
       procedure division.
           stop run.
