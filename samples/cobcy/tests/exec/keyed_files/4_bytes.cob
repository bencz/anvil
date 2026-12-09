      * Records read back as they were written: a numeric item holding
      * letters (a group moved over it), records of varying length with
      * their RECORD VARYING DEPENDING ON item, and a file read through
      * another description of its record (text items split otherwise;
      * a numeric item where the table has text is status 39).
       identification division.
       program-id. keyed-bytes.
       environment division.
       input-output section.
       file-control.
           select notes assign to "notes.dbf"
               organization is relative
               access mode is dynamic
               relative key is note-number
               file status is note-status.
           select codes assign to "codes.dbf"
               organization is indexed
               access mode is dynamic
               record key is code-key
               file status is code-status.
           select codes-again assign to "codes.dbf"
               organization is indexed
               access mode is sequential
               record key is whole-key
               file status is again-status.
           select codes-as-text assign to "codes.dbf"
               organization is indexed
               access mode is sequential
               record key is text-key
               file status is text-status.
       data division.
       file section.
       fd notes
           record is varying in size from 3 to 20 characters
           depending on note-length.
       01 note-record pic x(20).
       fd codes.
       01 code-record.
           05 code-key pic x(4).
           05 code-count pic 9(4).
           05 code-text pic x(6).
       fd codes-again.
       01 again-record.
           05 whole-key pic x(4).
           05 again-count pic 9(4).
           05 again-text-1 pic x(2).
           05 again-text-2 pic x(4).
       fd codes-as-text.
       01 text-record.
           05 text-key pic x(4).
           05 text-rest pic x(10).
       working-storage section.
       01 text-status pic xx.
       01 note-number pic 99.
       01 note-length pic 99.
       01 note-status pic xx.
       01 code-status pic xx.
       01 again-status pic xx.
       01 raw-group.
           05 filler pic x(4) value "K001".
           05 filler pic x(4) value "AB12".
           05 filler pic x(6) value "letter".
       01 done pic x.
       procedure division.
           open output notes.
           move 1 to note-number.
           move 5 to note-length.
           move "short" to note-record.
           write note-record.
           move 2 to note-number.
           move 17 to note-length.
           move "seventeen letters" to note-record.
           write note-record.
           close notes.
           open input notes.
           move "n" to done.
           perform until done = "y"
               read notes next
                   at end move "y" to done
                   not at end display "note " note-number " length "
                       note-length " " note-record (1:note-length)
               end-read
           end-perform.
           close notes.

           open output codes.
           move raw-group to code-record.
           write code-record.
           move "K002" to code-key.
           move 42 to code-count.
           move "number" to code-text.
           write code-record.
           close codes.
           open input codes.
           move "K001" to code-key.
           read codes.
           display "raw " code-record " " code-status.
           close codes.
           open input codes-again.
           move "n" to done.
           perform until done = "y"
               read codes-again
                   at end move "y" to done
                   not at end display "again " again-record " "
                       again-status
               end-read
           end-perform.
           close codes-again.
           open input codes-as-text.
           display "as text " text-status.
           stop run.
