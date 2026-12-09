      * SORT by a signed DISPLAY key and by a signed packed key orders by
      * value: negative numbers first.
       identification division.
       program-id. review-sort-keys.
       environment division.
       input-output section.
       file-control.
           select work-file assign to "sortwork".
       data division.
       file section.
       sd work-file.
       01 work-record.
           05 signed-key pic s9(3).
           05 packed-key pic s9(3) packed-decimal.
           05 label-text pic x(4).
       working-storage section.
       01 done-flag pic x value "n".
       procedure division.
           sort work-file on ascending key signed-key
               input procedure is fill-records
               output procedure is show-records.
           move "n" to done-flag.
           sort work-file on descending key packed-key
               input procedure is fill-records
               output procedure is show-records.
           stop run.
       fill-records.
           move -5 to signed-key move 7 to packed-key
           move "a" to label-text release work-record.
           move 12 to signed-key move -30 to packed-key
           move "b" to label-text release work-record.
           move -100 to signed-key move 0 to packed-key
           move "c" to label-text release work-record.
           move 0 to signed-key move -2 to packed-key
           move "d" to label-text release work-record.
       show-records.
           move "n" to done-flag.
           perform until done-flag = "y"
               return work-file
                   at end move "y" to done-flag
                   not at end display label-text with no advancing
               end-return
           end-perform.
           display " ".
