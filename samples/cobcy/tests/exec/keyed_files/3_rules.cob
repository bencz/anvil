      * WRITE on an indexed file of sequential access opened I-O is
      * status 48; a relative WRITE far past the end leaves empty slots
      * READ NEXT skips; numeric keys of every usage order as numbers.
       identification division.
       program-id. keyed-rules.
       environment division.
       input-output section.
       file-control.
           select stock assign to "stock.dbf"
               organization is indexed
               access mode is sequential
               record key is s-id
               file status is stock-status.
           select slots assign to "far.dbf"
               organization is relative
               access mode is dynamic
               relative key is slot-number
               file status is slot-status.
           select amounts assign to "amounts.dbf"
               organization is indexed
               access mode is dynamic
               record key is a-id
               alternate record key is a-zoned with duplicates
               alternate record key is a-packed with duplicates
               alternate record key is a-native with duplicates
               file status is amount-status.
       data division.
       file section.
       fd stock.
       01 s-rec.
           05 s-id pic 9(3).
           05 s-name pic x(5).
       fd slots.
       01 slot-rec pic x(4).
       fd amounts.
       01 a-rec.
           05 a-id pic 9.
           05 a-zoned pic s9(3)v9.
           05 a-packed pic s9(5) comp-3.
           05 a-native pic s9(4) comp-5.
       working-storage section.
       01 stock-status pic xx.
       01 slot-status pic xx.
       01 amount-status pic xx.
       01 slot-number pic 9(5).
       01 done pic x.
       procedure division.
           open output stock.
           move 1 to s-id.
           move "bolt" to s-name.
           write s-rec.
           close stock.
           open i-o stock.
           move 2 to s-id.
           write s-rec.
           display "write i-o sequential " stock-status.
           close stock.

           open output slots.
           move 50000 to slot-number.
           write slot-rec from "far"
               invalid key display "wrong"
           end-write.
           close slots.
           open input slots.
           move "n" to done.
           perform until done = "y"
               read slots next
                   at end move "y" to done
                   not at end display "slot " slot-number " " slot-rec
               end-read
           end-perform.
           close slots.

           open output amounts.
           move 1 to a-id.
           move 12.5 to a-zoned.
           move 7 to a-packed.
           move 300 to a-native.
           write a-rec.
           move 2 to a-id.
           move -3 to a-zoned.
           move -20 to a-packed.
           move -1 to a-native.
           write a-rec.
           move 3 to a-id.
           move 0 to a-zoned.
           move 7 to a-packed.
           move 2 to a-native.
           write a-rec.
           close amounts.
           open input amounts.
           move -999 to a-zoned.
           start amounts key is not less than a-zoned.
           perform list-amounts.
           move -99999 to a-packed.
           start amounts key is greater than a-packed.
           perform list-amounts.
           move -9999 to a-native.
           start amounts key is not less than a-native.
           perform list-amounts.
           close amounts.
           stop run.
       list-amounts.
           move "n" to done.
           perform until done = "y"
               read amounts next
                   at end move "y" to done
                   not at end display "order " a-id " " amount-status
               end-read
           end-perform.
