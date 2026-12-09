      * A paragraph and a data item may share a name (they are of
      * different name classes): PERFORM of it performs the paragraph,
      * PERFORM of it with TIMES counts with the item.
       identification division.
       program-id. review-perform-shared-name.
       data division.
       working-storage section.
       01 step-count pic 9 value 2.
       01 work pic 9 value 0.
       procedure division.
       main-paragraph.
           perform work.
           perform work step-count times.
           perform step-count times
               display "inline"
           end-perform.
           display "work item " work.
           stop run.
       work.
           display "paragraph work".
