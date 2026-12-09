      * Sections and paragraphs: PERFORM of a paragraph, of a range (THRU)
      * and of a section, TIMES, UNTIL with TEST BEFORE and AFTER, VARYING
      * with AFTER (the inner FROM taking the new outer value), inline
      * PERFORM with EXIT PERFORM [CYCLE], a GO TO out of a range that comes
      * back to its end, nested ranges, GO TO DEPENDING ON, EXIT PARAGRAPH,
      * EXIT SECTION, and paragraphs of a range reached by fall-through.
       identification division.
       program-id. perform-ranges.
       data division.
       working-storage section.
       01 n pic 9 value 0.
       01 i pic 9.
       01 j pic 9.
       01 k pic 9.
       01 times-count pic 9 value 2.
       procedure division.
       main-control section.
       begin.
           display "main".
           perform para-a.
           perform para-a thru para-c.
           perform sect-two.
           perform para-b times-count times.
           perform para-count until n = 3.
           perform para-count with test after until n >= 3.
           perform varying i from 1 by 1 until i > 2
                   after j from 1 by 1 until j > 2
               display "i" i " j" j
           end-perform.
           perform varying i from 1 by 1 until i > 3
                   after j from i by 1 until j > 3
               display i j with no advancing
           end-perform.
           display " triangle".
           perform jump-start thru jump-exit.
           display "back from jump".
           perform outer-para.
           perform depending-test thru dep-end.
           perform exit-paragraph-test.
           perform sect-exit.
           perform with test after varying k from 1 by 1 until k >= 3
               display "k" k with no advancing
           end-perform.
           display space.
           perform 5 times
               add 1 to n
               if n = 6
                   exit perform cycle
               end-if
               if n = 8
                   exit perform
               end-if
               display "n" n with no advancing
           end-perform.
           display space.
           display "into para-a by fall-through".
       para-a.
           display "a".
       para-b.
           display "b".
       para-c.
           display "c".
       after-c.
           go to finish.
       para-count.
           add 1 to n.
           display "count " n.
       jump-start.
           display "jump-start".
           go to outside.
       jump-middle.
           display "never".
       jump-exit.
           exit.
       outside.
           display "outside".
           go to jump-exit.
       outer-para.
           display "outer in".
           perform inner-para.
           display "outer out".
       inner-para.
           display "inner".
       depending-test.
           move 2 to i.
           go to dep-one dep-two dep-three depending on i.
           display "no branch".
       dep-one.
           display "one".
           go to dep-end.
       dep-two.
           display "two".
           go to dep-end.
       dep-three.
           display "three".
       dep-end.
           exit.
       exit-paragraph-test.
           display "before exit paragraph".
           exit paragraph.
           display "skipped".
       sect-two section.
       s2-one.
           display "s2-1".
       s2-two.
           display "s2-2".
       sect-exit section.
       se-one.
           display "se-1".
           exit section.
       se-two.
           display "se-2 skipped".
       finish-section section.
       finish.
           display "finish".
           stop run.
