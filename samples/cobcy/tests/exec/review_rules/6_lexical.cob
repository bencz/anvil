      * A comment entry goes on over lines of area B that start with
      * DATA, ID or END; a COPY on a debugging line is left out without
      * WITH DEBUGGING MODE; INSPECT TALLYING takes several counters.
       identification division.
       program-id. review-lexical.
       author. someone who writes
           data about the program
           id cards and
           end of the entry.
       environment division.
       data division.
       working-storage section.
       01 text-item pic x(10) value "ABABXBAB".
       01 pattern pic x value "A".
       01 count-a pic 99 value 0.
       01 count-b pic 99 value 0.
      D    copy no-such-copybook.
       procedure division.
           inspect text-item tallying count-a for all pattern
               count-b for all "B".
           display "a " count-a " b " count-b.
           stop run.
