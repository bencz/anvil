      * OPEN EXTEND of a text file whose last line has no line feed: the
      * next line starts on a line of its own.
       identification division.
       program-id. review-extend-line.
       environment division.
       input-output section.
       file-control.
           select text-file assign to "unended.txt"
               organization is line sequential.
       data division.
       file section.
       fd text-file.
       01 text-line pic x(10).
       working-storage section.
       01 at-end pic x value "n".
       procedure division.
           open extend text-file.
           write text-line from "second".
           close text-file.
           open input text-file.
           perform until at-end = "y"
               read text-file
                   at end move "y" to at-end
                   not at end display "line [" text-line "]"
               end-read
           end-perform.
           close text-file.
           stop run.
