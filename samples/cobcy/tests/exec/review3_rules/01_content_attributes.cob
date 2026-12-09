      * An elementary item passed BY CONTENT, or a record read INTO
      * another item, keeps its own attributes afterwards: the copy is
      * of its bytes and leaves the item a number.
       identification division.
       program-id. review-content-attributes.
       environment division.
       input-output section.
       file-control.
           select number-file assign to "numbers.dat"
               organization is line sequential.
       data division.
       file section.
       fd number-file.
       01 number-record pic s9(5) sign leading separate.
       working-storage section.
       01 binary-item pic s9(4) comp value -12.
       01 display-item pic s9(4) value -34.
       01 into-area pic x(6).
       01 result-value pic s9(6).
       procedure division.
           call "take-content" using by content binary-item.
           call "take-content" using by content display-item.
           display "binary " binary-item " display " display-item.
           add 1 to binary-item display-item.
           display "binary " binary-item " display " display-item.
           open output number-file.
           move -123 to number-record.
           write number-record.
           close number-file.
           open input number-file.
           read number-file into into-area.
           close number-file.
           move number-record to result-value.
           add 1 to result-value.
           display "into [" into-area "] record plus 1 " result-value.
           stop run.

       identification division.
       program-id. take-content.
       data division.
       linkage section.
       01 received pic x(2).
       procedure division using received.
           goback.
       end program take-content.
       end program review-content-attributes.
