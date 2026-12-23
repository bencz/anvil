      * MOVE and comparison of bytes at computed addresses: subscripted
      * items, reference modification with a computed start, a group
      * receiver of numeric senders, a group with OCCURS DEPENDING ON,
      * MOVE CORRESPONDING, INITIALIZE REPLACING, HIGH-VALUE and
      * LOW-VALUE fills, a JUSTIFIED receiver of a group and of a
      * figurative constant, relations of equal sizes with a literal and
      * between a group and an alphanumeric item, and relations of
      * unequal sizes (padded with spaces).
       identification division.
       program-id. computed-moves.
       data division.
       working-storage section.
       01 tab.
           05 t pic x(4) occurs 5 times.
       01 i pic 9 value 2.
       01 j pic 9 value 4.
       01 text12 pic x(12) value "abcdefghijkl".
       01 got3 pic x(3).
       01 num4 pic s9(4) value -12.
       01 grp6.
           05 g6-a pic x(3).
           05 g6-b pic x(3).
       01 n pic 9 value 3.
       01 odo-grp.
           05 odo-e pic x(2) occurs 1 to 5 times depending on n.
       01 src-rec.
           05 alpha pic x(4) value "AAAA".
           05 beta pic x(6) value "BBBBBB".
           05 gamma pic 99 value 12.
       01 dst-rec.
           05 gamma pic 99.
           05 alpha pic x(2).
           05 beta pic x(8).
       01 repl-grp.
           05 r-a pic x(4) value "zzzz".
           05 r-n pic 9(2) value 99.
           05 r-b pic x(3) value "yyy".
       01 hv pic x(5).
       01 lv pic x(5).
       01 eight pic x(8) value "12345678".
       01 pair-grp.
           05 p-a pic x(4) value "same".
           05 p-b pic x(4) value "text".
       01 pair-x pic x(8) value "sametext".
       01 just6 pic x(6) justified right.
       01 short-grp.
           05 sg pic x(3) value "grp".
       procedure division.
           move "one " to t(1).
           move "two " to t(2).
           move "thr " to t(3).
           move "four" to t(4).
           move "five" to t(5).
           move t(i) to t(j).
           display "[" tab "]".
           if t(i) = t(j)
               display "subscripts equal"
           end-if.
           if t(i) = t(1)
               display "wrong"
           else
               display "subscripts differ"
           end-if.
           move text12(i:3) to got3.
           display "[" got3 "]".
           move "XYZ" to text12(j:3).
           display "[" text12 "]".
           if text12(j:3) = "XYZ"
               display "refmod equal"
           end-if.
           if text12(i:3) = got3
               display "refmod sender equal"
           end-if.
           move num4 to grp6.
           display "[" grp6 "]".
           move 345 to grp6.
           display "[" grp6 "]".
           move -7 to grp6.
           display "[" grp6 "]".
           move "abcdefghij" to odo-grp.
           display "[" odo-grp "]".
           move 5 to n.
           move "abcdefghijkl" to odo-grp.
           display "[" odo-grp "]".
           move corresponding src-rec to dst-rec.
           display "[" dst-rec "]".
           initialize repl-grp replacing alphanumeric by "Q".
           display "[" repl-grp "]".
           move high-value to hv.
           move low-value to lv.
           if hv = high-value
               display "high"
           end-if.
           if lv = low-value
               display "low"
           end-if.
           if hv > lv
               display "high above low"
           end-if.
           if eight = "12345678"
               display "literal equal"
           end-if.
           if eight < "12345679"
               display "literal less"
           end-if.
           if pair-grp = pair-x
               display "group equal"
           end-if.
           move "sametexu" to pair-x.
           if pair-grp < pair-x
               display "group less"
           end-if.
           move short-grp to just6.
           display "[" just6 "]".
           move all "k" to just6.
           display "[" just6 "]".
           if got3 = "bcd   "
               display "padded equal"
           end-if.
           if got3 > text12
               display "shorter greater"
           end-if.
           if text12 < got3
               display "longer less"
           end-if.
           stop run.
