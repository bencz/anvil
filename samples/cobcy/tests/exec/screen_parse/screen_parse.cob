      * A SCREEN SECTION and the CRT STATUS and CURSOR special names in a
      * program that does not DISPLAY or ACCEPT its screens: it never takes
      * the terminal, and its plain DISPLAY goes to the standard output.
       identification division.
       program-id. screen-parse.
       environment division.
       configuration section.
       special-names.
           crt status is key-status
           cursor is cursor-position.
       data division.
       working-storage section.
       01 key-status pic 9(4).
       01 cursor-position pic 9(4).
       01 customer-name pic x(20) value "nobody".
       01 amount pic 9(5)v99.
       screen section.
       01 entry-screen blank screen foreground-color 7 background-color 1.
           05 line 1 column 10 value "CUSTOMER ENTRY" highlight.
           05 line plus 2 column 5 value "Name:".
           05 name-field line 3 column 12 pic x(20) using customer-name
              reverse-video auto required.
           05 line 4 column 5 value "Amount:" bell.
           05 amount-field line 4 col 13 pic zzzz9.99 from amount
              to amount secure full.
           05 line 6 column 1 erase eol.
           05 blank line.
       procedure division.
           display "screens defined, not used: " customer-name.
           stop run.
