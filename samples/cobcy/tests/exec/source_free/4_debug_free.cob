>>SOURCE FORMAT IS FREE
*> A ">>D" line is a debugging line (ISO 2002): program text WITH
*> DEBUGGING MODE, as a "D" line of the fixed format is.
identification division.
program-id. debug-free.
environment division.
configuration section.
source-computer. with debugging mode.
procedure division.
display "always".
>>D display "debugging line".
>>D display "another".
stop run.
end program debug-free.
