      * Rules of the standard the NIST CCVS85 suite checks: a group VALUE
      * over a table, literals compared as written, scaling positions in a
      * MOVE to alphanumeric, MOVE CORRESPONDING into a table element,
      * insertion characters inside a floating string, VALUE ignoring
      * JUSTIFIED and BLANK WHEN ZERO, a group moved to a JUSTIFIED item,
      * INSPECT of a signed item, INITIALIZE of an alphanumeric edited item,
      * a larger 01 REDEFINES, a receiving group with its own OCCURS
      * DEPENDING ON object, a group SIGN clause, subscripts and function
      * arguments, ALTER, STOP literal and switch conditions.
       identification division.
       program-id. standard-rules.
       environment division.
       configuration section.
       special-names.
           switch-1 is first-switch on status is first-on
                                    off status is first-off.
       data division.
       working-storage section.
       01 arr value "066037100070044".
           02 ind occurs 5 times pic 9(3).
       01 grp-12.
           02 filler pic xx value "01".
           02 filler pic x(10) value "2345678912".
       01 scaled pic s9pp value 200.
       01 text3 pic x(3).
       01 source-group.
           02 alpha pic xx value "ab".
           02 beta pic 9 value 7.
       01 table-group.
           02 slot occurs 2 times.
               03 beta pic 9.
               03 alpha pic xx.
       01 money-ed pic $$$,999.99.
       01 just-value pic x(4) justified right value "xy".
       01 bwz-value pic 999 value "000" blank when zero.
       01 just-target pic x(7) justified right.
       01 signed-n pic s9(5) value -12345.
       01 fives pic 99 value 0.
       01 edited-x pic xxbxx/xx.
       01 short-01 pic x(4) value "abcd".
       01 long-01 redefines short-01 pic x(8).
       01 odo-source.
           02 os-count pic 9 value 3.
           02 os-item pic x occurs 1 to 5 depending on os-count.
       01 odo-target.
           02 ot-count pic 9 value 1.
           02 ot-item pic x occurs 1 to 5 depending on ot-count.
       01 commas pic 9,9,.
       01 leading-group sign leading separate.
           02 unsigned-part pic 99 value 12.
           02 signed-part pic s99 value -3.
       01 counter pic 9 value 0.
       01 times-table value "23".
           02 times-entry pic 9 occurs 2.
       01 twins value "1213".
           02 twin occurs 2.
               03 twin-digit pic 9 occurs 2.
       01 a pic 9 value 2.
       01 b pic 9 value 3.
       01 result pic s9(5)v9(4).
       procedure division.
           display "table value " ind(5).
           if grp-12 = 012345678912 display "literal as written".
           move scaled to text3.
           display "scaled " text3.
           move "ab" to alpha of source-group.
           move corresponding source-group to slot(2).
           display "corresponding [" table-group "]".
           move 987.65 to money-ed.
           display "[" money-ed "]".
           display "[" just-value "][" bwz-value "]".
           move source-group to just-target.
           display "[" just-target "]".
           inspect signed-n tallying fives for all "5".
           display "fives " fives.
           initialize edited-x.
           display "[" edited-x "]".
           move "12345678" to long-01.
           display "[" short-01 "][" long-01 "]".
           move "abc" to odo-source(2:3).
           move odo-source to odo-target.
           display "odo " ot-count " [" odo-target "]".
           move 123 to commas.
           display "[" commas "]".
           display "[" leading-group "]".
           perform add-one times-entry (2) times.
           display "counter " counter.
           display "twin " twin-digit (+2 +1).
           display "max " function max(a, (b + 1)).
           display "sum " function sum(ind(all)).
           compute result = function log(.5).
           display "log " result.
           if first-off and not first-on display "switch off".
           go to altered.
       next-step.
           alter altered to proceed to final-step.
           go to altered.
       altered.
           go to next-step.
       final-step.
           stop "stop literal goes on".
           stop run.
       add-one.
           add 1 to counter.
