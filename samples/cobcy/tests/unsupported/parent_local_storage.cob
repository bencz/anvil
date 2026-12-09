      * expect: 'counter' of a containing program's LOCAL-STORAGE is not addressable here
      * A nested program cannot reach its parent's LOCAL-STORAGE (another frame).
       identification division.
       program-id. parent-local-storage.
       data division.
       local-storage section.
       01 counter pic 9 global.
       procedure division.
           call "inner".
           stop run.
       identification division.
       program-id. inner.
       procedure division.
           display counter.
           goback.
       end program inner.
       end program parent-local-storage.
