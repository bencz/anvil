      * WRITE BEFORE ADVANCING 0 (ISO 1989: no advance after the record)
      * leaves the device at the start of the same line: AFTER 0 and
      * BEFORE print over it, AFTER 1 goes on to the next line.
       identification division.
       program-id. review-advancing-zero.
       environment division.
       input-output section.
       file-control.
           select print-file assign to "printed.txt"
               organization is line sequential.
       data division.
       file section.
       fd print-file.
       01 print-line pic x(3).
       procedure division.
           open output print-file.
           write print-line from "AAA" before advancing 0 lines.
           write print-line from "___" after advancing 0 lines.
           write print-line from "BBB" before advancing 0 lines.
           write print-line from "CCC" after advancing 1 line.
           write print-line from "DDD" after advancing 2 lines.
           close print-file.
           stop run.
