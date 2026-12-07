      * The environment division may be left out (COBOL-85), and a string
      * literal holds any character but a newline, "" standing for ".
      * A name may start with digits (100-greet).
        identification division.
            program-id. source-form.
        data division.
        working-storage section.
            01 answer    picture x(20) value is "yes? {ok} ~ ^ &".
        procedure division.
            display "what? ""quoted"" text".
            display "[", answer, "]".
            display """".
            perform 100-greet.
            stop run.
        100-greet.
            display "a paragraph name may start with digits".
