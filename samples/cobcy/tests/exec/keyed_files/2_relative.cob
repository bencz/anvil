      * A relative file with dynamic access: WRITE by relative key (22
      * for an occupied slot), READ NEXT over the gaps, START, DELETE
      * and READ by key (23 for a missing record, also in an absent
      * OPTIONAL file).
       identification division.
       program-id. relative-file.
       environment division.
       input-output section.
       file-control.
           select slots assign to "slots.dat"
               organization is relative
               access mode is dynamic
               relative key is slot-number
               file status is slot-status.
           select optional absent assign to "absent.dat"
               organization is relative
               access mode is random
               relative key is slot-number
               file status is absent-status.
       data division.
       file section.
       fd slots.
       01 slot-rec pic x(5).
       fd absent.
       01 absent-rec pic x(5).
       working-storage section.
       01 slot-number pic 99.
       01 slot-status pic xx.
       01 absent-status pic xx.
       01 done pic x.
       procedure division.
           open output slots.
           move 2 to slot-number.
           write slot-rec from "two".
           move 5 to slot-number.
           write slot-rec from "five".
           move 7 to slot-number.
           write slot-rec from "seven".
           move 5 to slot-number.
           write slot-rec from "again"
               invalid key display "occupied " slot-status
           end-write.
           close slots.
           open i-o slots.
           move "n" to done.
           perform until done = "y"
               read slots next
                   at end move "y" to done
                   not at end display slot-number " " slot-rec
               end-read
           end-perform.
           move 3 to slot-number.
           start slots key is greater than slot-number.
           read slots next.
           display "after start " slot-number " " slot-rec.
           move 5 to slot-number.
           delete slots.
           read slots
               invalid key display "missing " slot-status
           end-read.
           close slots.
           open input absent.
           display "absent open " absent-status.
           move 1 to slot-number.
           read absent
               invalid key display "absent read " absent-status
           end-read.
           close absent.
           stop run.
