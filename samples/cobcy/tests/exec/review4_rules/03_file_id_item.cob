      * VALUE OF FILE-ID IS data-name: the item's value, its blanks
      * trimmed, names the file at OPEN (over the ASSIGN name).
       identification division.
       program-id. review-file-id-item.
       environment division.
       input-output section.
       file-control.
           select named-file assign to "unused.txt"
               organization is line sequential.
       data division.
       file section.
       fd named-file
           value of file-id is file-name.
       01 named-record pic x(10).
       working-storage section.
       01 file-name pic x(20).
       procedure division.
           move "fileid1.txt" to file-name.
           open output named-file.
           write named-record from "first".
           close named-file.
           move "fileid2.txt" to file-name.
           open output named-file.
           write named-record from "second".
           close named-file.
           move "fileid1.txt" to file-name.
           open input named-file.
           read named-file.
           display "read back [" named-record "]".
           close named-file.
           stop run.
