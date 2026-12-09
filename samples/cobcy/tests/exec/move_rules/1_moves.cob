      * MOVE between the categories: numeric to alphanumeric (the digits),
      * alphanumeric editing, numeric editing (floating insertion before
      * and after the point, check protection, fixed insertion), de-editing,
      * scaling positions, group moves, MOVE CORRESPONDING, reference
      * modification, INITIALIZE with REPLACING, ALL and figurative
      * constants.
       identification division.
       program-id. moves-categories.
       data division.
       working-storage section.
       01 num5 pic 9(5) value 12345.
       01 snum pic s9(3)v99 value -12.34.
       01 alnum10 pic x(10).
       01 alpha5 pic a(5).
       01 alnum-ed pic xxbxx/xx.
       01 num-ed pic $$,$$9.99-.
       01 num-ed2 pic $$$.$$.
       01 num-ed3 pic ***,**9.99.
       01 num-ed4 pic +++9.
       01 num-ed5 pic 99/99/99.
       01 num-ed6 pic 999990.
       01 deed pic 9(4)v99.
       01 pscale pic 99ppp.
       01 pscale2 pic vpp99.
       01 fraction5 pic 9v9(4).
       01 grp.
           05 g-a pic x(3).
           05 g-n pic 99.
       01 src-grp.
           05 g-n pic 99 value 7.
           05 g-a pic x(3) value "abc".
           05 g-x pic x value "z".
       01 text20 pic x(20) value "hello world".
       procedure division.
           move num5 to alnum10.
           display "[" alnum10 "]".
           move snum to alnum10.
           display "[" alnum10 "]".
           move "abcde" to alpha5.
           display "[" alpha5 "]".
           move "abcdefgh" to alnum-ed.
           display "[" alnum-ed "]".
           move 1234.5 to num-ed.
           display "[" num-ed "]".
           move -12.34 to num-ed.
           display "[" num-ed "]".
           move 0.05 to num-ed2.
           display "[" num-ed2 "]".
           move 12.3 to num-ed2.
           display "[" num-ed2 "]".
           move 1234.5 to num-ed3.
           display "[" num-ed3 "]".
           move 0 to num-ed3.
           display "[" num-ed3 "]".
           move -5 to num-ed4.
           display "[" num-ed4 "]".
           move 7 to num-ed4.
           display "[" num-ed4 "]".
           move 120726 to num-ed5.
           display "[" num-ed5 "]".
           move 1234 to num-ed6.
           display "[" num-ed6 "]".
           move -12.34 to num-ed.
           move num-ed to deed.
           display "de-edited " deed.
           move 12345 to pscale.
           display "pscale " pscale.
           move pscale to num-ed6.
           display "[" num-ed6 "]".
           move .0012 to pscale2.
           display "pscale2 " pscale2.
           move pscale2 to fraction5.
           display "fraction " fraction5.
           move src-grp to grp.
           display "group " grp.
           move corresponding src-grp to grp.
           display "corresponding " grp.
           display text20(7:5).
           move "W" to text20(7:1).
           display "[" text20(1:5) "][" text20(7:) "]".
           move num5(2:3) to alnum10.
           display "[" alnum10 "]".
           initialize grp.
           display "[" grp "]".
           initialize src-grp replacing numeric data by 9
                                        alphanumeric data by "q".
           display "[" src-grp "]".
           move all "ab" to alnum10.
           display "[" alnum10 "]".
           move zeros to alnum10.
           display "[" alnum10 "]".
           move quote to alpha5.
           display "[" alpha5 "]".
           stop run.
