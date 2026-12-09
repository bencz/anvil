      * EXIT SECTION in the last paragraph of a PERFORM's range returns
      * to the PERFORM, as the end of that paragraph does.
       identification division.
       program-id. review-exit-section.
       procedure division.
       main-section section.
       start-here.
           perform p2.
           display "back from p2".
           perform first-section.
           display "back from first-section".
           stop run.
       first-section section.
       p1.
           display "p1".
       p2.
           display "p2".
           exit section.
           display "not after exit section".
       second-section section.
       p3.
           display "p3: fell through".
