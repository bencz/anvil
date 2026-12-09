      * An empty SPECIAL-NAMES paragraph before the INPUT-OUTPUT SECTION.
       identification division.
       program-id. review-empty-special-names.
       environment division.
       configuration section.
       special-names.
       input-output section.
       file-control.
           select out-file assign to "empty-names.txt"
               organization is line sequential.
       data division.
       file section.
       fd out-file.
       01 out-record pic x(5).
       procedure division.
           open output out-file.
           close out-file.
           display "an empty SPECIAL-NAMES".
           stop run.
