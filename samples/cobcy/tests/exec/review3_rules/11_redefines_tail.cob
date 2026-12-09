      * A record extended by a larger REDEFINES: an INITIAL program and
      * LOCAL-STORAGE start with the whole storage in its initial state,
      * the extension included.
       identification division.
       program-id. review-redefines-tail.
       procedure division.
           call "initial-sub".
           call "initial-sub".
           call "local-sub".
           call "local-sub".
           stop run.

       identification division.
       program-id. initial-sub is initial.
       data division.
       working-storage section.
       01 short-record pic x(2) value "AB".
       01 long-record redefines short-record pic x(6).
       01 shown pic x(6).
       procedure division.
           move long-record to shown.
           inspect shown replacing all low-value by ".".
           display "initial [" shown "]".
           move "ZZZZZZ" to long-record.
           goback.
       end program initial-sub.

       identification division.
       program-id. local-sub.
       data division.
       local-storage section.
       01 short-record pic x(2) value "CD".
       01 long-record redefines short-record pic x(6).
       working-storage section.
       01 shown pic x(6).
       procedure division.
           move long-record to shown.
           inspect shown replacing all low-value by ".".
           display "local [" shown "]".
           move "YYYYYY" to long-record.
           goback.
       end program local-sub.
       end program review-redefines-tail.
