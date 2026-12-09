      * A SCREEN SECTION shown and entered under the Dump driver
      * (compiled with -screen=dump, 1_screen.flags): literals, fields
      * FROM, TO and USING edited by their pictures, colors and
      * renditions, CRT STATUS and CURSOR IS, the extended DISPLAY and
      * ACCEPT AT a line and column, and plain DISPLAY and ACCEPT while
      * the screen holds the terminal. Each form feed of the input
      * (1_screen.stdin) shows the screen.
       identification division.
       program-id. screen-io.
       environment division.
       configuration section.
       special-names.
           crt status is key-status
           cursor is cursor-place.
       data division.
       working-storage section.
       01 first-line pic x(20) value "plain line first".
       01 customer-name pic x(10) value "Ada".
       01 balance pic s9(5)v99 value -1234.5.
       01 quantity pic 9(3) value 7.
       01 code-entered pic x(4).
       01 key-status pic 9(4).
       01 cursor-place pic 9(4) value 0.
       01 answer pic x(8).
       01 amount pic 9(4) value 0.
       screen section.
       01 customer-screen blank screen foreground-color 7.
           05 value "Customer" line 1 column 3 highlight.
           05 value "Name:" line 3 column 1.
           05 pic x(10) using customer-name reverse-video.
           05 value "Balance:" line 4 column 1.
           05 pic -zz,zz9.99 from balance column plus 2.
           05 value "Qty:" line 5 column 1.
           05 pic zz9 using quantity underline.
           05 value "Code:" line 6 column 1.
           05 pic x(4) to code-entered prompt character "." secure.
       procedure division.
           accept first-line.
           display customer-screen.
           accept customer-screen.
           display "status " key-status " name " customer-name
               " qty " quantity " code " code-entered.
           display "cursor " cursor-place.
           display "Answer?" at line 14 column 1 with highlight.
           accept answer at line 14 column 9.
           display "amount" line 15 column 1.
           accept amount line 15 column 8 with update.
           display "got " answer " " amount " " first-line.
           accept answer.
           display "plain accept " answer.
           accept omitted.
           display "key " key-status.
           stop run.
