      * A SORT in a program called from another SORT's OUTPUT PROCEDURE
      * has storage of its own: the outer sort's records stay.
       identification division.
       program-id. review-nested-sorts.
       environment division.
       input-output section.
       file-control.
           select outer-work assign to "outerwork".
       data division.
       file section.
       sd outer-work.
       01 outer-record pic x(5).
       working-storage section.
       01 done-flag pic x value "n".
       procedure division.
           sort outer-work on ascending key outer-record
               input procedure is fill-outer
               output procedure is show-outer.
           stop run.
       fill-outer.
           move "OUT-C" to outer-record release outer-record.
           move "OUT-A" to outer-record release outer-record.
           move "OUT-B" to outer-record release outer-record.
       show-outer.
           perform until done-flag = "y"
               return outer-work
                   at end move "y" to done-flag
                   not at end display outer-record
                       call "inner-sort"
               end-return
           end-perform.

       identification division.
       program-id. inner-sort.
       environment division.
       input-output section.
       file-control.
           select inner-work assign to "innerwork".
       data division.
       file section.
       sd inner-work.
       01 inner-record pic x(5).
       working-storage section.
       01 inner-done pic x.
       procedure division.
           move "n" to inner-done.
           sort inner-work on descending key inner-record
               input procedure is fill-inner
               output procedure is show-inner.
           goback.
       fill-inner.
           move "in-1" to inner-record release inner-record.
           move "in-2" to inner-record release inner-record.
       show-inner.
           perform until inner-done = "y"
               return inner-work
                   at end move "y" to inner-done
                   not at end display "  " inner-record
               end-return
           end-perform.
       end program inner-sort.
       end program review-nested-sorts.
