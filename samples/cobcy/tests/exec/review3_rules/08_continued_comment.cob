      * A comment line and a blank line between a literal and its
      * continuation leave the literal open (ISO 1989).
       identification division.
       program-id. review-continued-comment.
       data division.
       working-storage section.
       01 long-text pic x(70).
       procedure division.
           move "ABCDEFGHIJKKKKKKKKKKKKKKKKKKKKKKKKKKKKKKKKKKKKKKKKKKKKK
      * a comment between the two parts of the literal

      -    "LMNOP" to long-text.
           display long-text (1:10) "|" long-text (54:7).
           stop run.
