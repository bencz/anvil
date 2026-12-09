      * expect: CURRENCY SIGN 'Z': a digit, a letter of pictures, a space or punctuation is no currency sign
      * Z is a picture symbol: COBOL-85 forbids it as the currency sign.
       identification division.
       program-id. currency-sign-z.
       environment division.
       configuration section.
       special-names.
           currency sign is "Z".
       procedure division.
           stop run.
