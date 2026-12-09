>>SOURCE FORMAT IS FREE
*> Free format: program text from column 1 to the end of the line, "*>"
*> comments, literals joined with "&".
identification division.
program-id. source-free.
data division.
working-storage section.
01 greeting pic x(30) value "free " & 'format ' & "literal".
01 long-name-that-runs-past-column-seventy-two-in-free-format pic 9(3) value 123.
procedure division.
display greeting. *> a comment after the code
                                                                              display "text past column 72 counts" long-name-that-runs-past-column-seventy-two-in-free-format.
stop run.
