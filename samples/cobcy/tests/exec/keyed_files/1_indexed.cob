      * An indexed file with dynamic access: WRITE (INVALID KEY on a
      * duplicate), READ by key, START on the primary and on an
      * alternate key with duplicates, READ NEXT, DELETE, REWRITE (02
      * when it makes a duplicate alternate key; equal keys read in the
      * order they were written or rewritten) and the status codes.
       identification division.
       program-id. indexed-file.
       environment division.
       input-output section.
       file-control.
           select people assign to "people.dat"
               organization is indexed
               access mode is dynamic
               record key is p-id
               alternate record key is p-city with duplicates
               file status is people-status.
       data division.
       file section.
       fd people.
       01 p-rec.
           05 p-id pic 9(3).
           05 p-name pic x(6).
           05 p-city pic x(4).
       working-storage section.
       01 people-status pic xx.
       01 done pic x.
       procedure division.
           open output people.
           write p-rec from "003carl  rome".
           write p-rec from "001alice oslo".
           write p-rec from "002bob   rome".
           write p-rec from "001again oslo"
               invalid key display "duplicate " people-status
           end-write.
           close people.
           open i-o people.
           move 2 to p-id.
           read people
               invalid key display "wrong"
               not invalid key display "read " p-rec
           end-read.
           move 2 to p-id.
           start people key is not less than p-id.
           move "n" to done.
           perform until done = "y"
               read people next
                   at end move "y" to done
                   not at end display "next " p-rec
               end-read
           end-perform.
           move "rome" to p-city.
           start people key is equal to p-city
               invalid key display "wrong"
           end-start.
           move "n" to done.
           perform until done = "y"
               read people next
                   at end move "y" to done
                   not at end display "by city " p-rec
               end-read
           end-perform.
           move 1 to p-id.
           delete people
               invalid key display "wrong"
           end-delete.
           display "delete " people-status.
           move 1 to p-id.
           read people
               invalid key display "deleted " people-status
           end-read.
           move 3 to p-id.
           read people.
           move "carlos" to p-name.
           rewrite p-rec.
           display "rewrite " people-status.
           move 2 to p-id.
           read people.
           move "lima" to p-city.
           rewrite p-rec.
           display "new city " people-status.
           move 3 to p-id.
           read people.
           move "lima" to p-city.
           rewrite p-rec.
           display "duplicate city " people-status.
           move "lima" to p-city.
           start people key is equal to p-city.
           move "n" to done.
           perform until done = "y"
               read people next
                   at end move "y" to done
                   not at end display "lima in write order " p-rec
               end-read
           end-perform.
           move 9 to p-id.
           start people key > p-id
               invalid key display "start past the end " people-status
           end-start.
           close people.
           open input people.
           move "n" to done.
           perform until done = "y"
               read people next
                   at end move "y" to done
                   not at end display "final " p-rec
               end-read
           end-perform.
           close people.
           stop run.
