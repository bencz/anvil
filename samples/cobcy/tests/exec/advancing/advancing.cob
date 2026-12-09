      * WRITE ... BEFORE/AFTER ADVANCING n LINES and PAGE on a line
      * sequential file, mixed with plain WRITEs (each its own line).
       identification division.
       program-id. advancing.
       environment division.
       input-output section.
       file-control.
           select report-file assign to "report.txt"
               organization is line sequential.
       data division.
       file section.
       fd report-file.
       01 report-line pic x(5).
       working-storage section.
       01 skip pic 9 value 2.
       procedure division.
           open output report-file.
           write report-line from "title" after advancing page.
           write report-line from "one" after advancing skip lines.
           write report-line from "two" before advancing 1 line.
           write report-line from "three".
           write report-line from "four" after advancing 1.
           write report-line from "end" before advancing page.
           close report-file.
           stop run.
