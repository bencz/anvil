      * MOVE and comparison of alphanumeric items whose sizes are known:
      * shorter, longer and equal senders, groups both ways, a JUSTIFIED
      * receiver, overlapping storage through REDEFINES, items of
      * several hundred bytes, literals, figurative constants,
      * INITIALIZE, and relations of equal sizes.
       identification division.
       program-id. byte-moves.
       data division.
       working-storage section.
       01 short3 pic x(3) value "abc".
       01 mid8 pic x(8) value "12345678".
       01 long40 pic x(40).
       01 just8 pic x(8) justified right.
       01 alpha6 pic a(6).
       01 big-a pic x(300).
       01 big-b pic x(300).
       01 grp.
           05 g-a pic x(4) value "wxyz".
           05 g-n pic 99 value 42.
       01 grp2.
           05 h-a pic x(10).
       01 area20 pic x(20) value "abcdefghijklmnopqrst".
       01 area-r redefines area20.
           05 head5 pic x(5).
           05 rest15 pic x(15).
       01 left10 pic x(10) value "same text ".
       01 right10 pic x(10) value "same text ".
       01 other10 pic x(10) value "same texu ".
       01 init-grp.
           05 ig-a pic x(5) value "hello".
           05 ig-n pic 9(3) value 123.
           05 ig-t pic x(2) occurs 3 times value "ab".
       procedure division.
           move short3 to mid8.
           display "[" mid8 "]".
           move "a much longer sender than the receiver can hold"
               to mid8.
           display "[" mid8 "]".
           move mid8 to long40.
           display "[" long40 "]".
           move short3 to just8.
           display "[" just8 "]".
           move "hello" to alpha6.
           display "[" alpha6 "]".
           move grp to mid8.
           display "[" mid8 "]".
           move mid8 to grp2.
           display "[" grp2 "]".
           move short3 to grp.
           display "[" grp "]".
           move area20 to rest15.
           display "[" area20 "]".
           move all "xy" to big-a.
           move big-a to big-b.
           move "tail" to big-b(297:4).
           display big-b(1:6) " " big-b(295:6).
           if big-a = big-b
               display "big equal"
           else
               display "big differ"
           end-if.
           move big-a to big-b.
           if big-a = big-b
               display "big equal"
           else
               display "big differ"
           end-if.
           if left10 = right10
               display "equal"
           end-if.
           if left10 < other10
               display "less"
           end-if.
           if other10 > left10
               display "greater"
           end-if.
           if left10 not = other10
               display "not equal"
           end-if.
           evaluate left10
               when other10 display "evaluate other"
               when right10 display "evaluate right"
           end-evaluate.
           initialize init-grp.
           display "[" init-grp "]".
           move zero to mid8.
           display "[" mid8 "]".
           move all "q" to mid8.
           display "[" mid8 "]".
           move spaces to grp.
           display "[" grp "]".
           move quote to short3.
           display "[" short3 "]".
           stop run.
