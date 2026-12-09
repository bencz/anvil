      * START KEY may name an item of another record of the file at the
      * key's place: the records of an FD share one area.
       identification division.
       program-id. review-start-other-record.
       environment division.
       input-output section.
       file-control.
           select keyed-file assign to "startkeys.dbf"
               organization is indexed
               access mode is dynamic
               record key is key-id
               file status is keyed-status.
       data division.
       file section.
       fd keyed-file.
       01 keyed-record.
           05 key-id pic x(3).
           05 key-text pic x(5).
       01 other-view.
           05 other-key pic x(3).
           05 other-text pic x(5).
       working-storage section.
       01 keyed-status pic xx.
       procedure division.
           open output keyed-file.
           write keyed-record from "K01first".
           write keyed-record from "K02secnd".
           close keyed-file.
           open input keyed-file.
           move "K02" to other-key.
           start keyed-file key is equal to other-key.
           read keyed-file next.
           display "start by another record's item " keyed-status " "
               keyed-record.
           close keyed-file.
           stop run.
