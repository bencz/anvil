      * DECIMAL-POINT IS COMMA holds for the screen fields of signed
      * DISPLAY, BINARY, COMP-5 and packed items: -123,45 shows with a
      * comma, and "12,5" typed reads as 12,50.
       identification division.
       program-id. screen-decimal-comma.
       environment division.
       configuration section.
       special-names.
           decimal-point is comma.
       data division.
       working-storage section.
       01 shown-binary pic s9(3)v99 binary value -123,45.
       01 shown-display pic s9(3)v99 value -123,45.
       01 shown-comp5 pic s9(3)v99 comp-5 value -123,45.
       01 typed pic s9(3)v99 packed-decimal value 0.
       screen section.
       01 comma-screen.
           05 pic s9(3)v99 from shown-binary line 1 column 1.
           05 pic s9(3)v99 from shown-display line 2 column 1.
           05 pic s9(3)v99 from shown-comp5 line 3 column 1.
           05 pic s9(3)v99 using typed line 4 column 1.
       procedure division.
           display comma-screen.
           accept comma-screen.
           display "typed " typed.
           stop run.
