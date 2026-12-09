>>SOURCE FORMAT IS FREE
*> Without DEBUGGING MODE a ">>D" line is a comment.
identification division.
program-id. debug-free-off.
procedure division.
display "always".
>>D display "not compiled".
stop run.
