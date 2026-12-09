      * DISPLAY of an item inside a screen takes the clauses of the
      * groups that contain it (here the group's colors and HIGHLIGHT).
       identification division.
       program-id. screen-group-clauses.
       data division.
       screen section.
       01 whole-screen foreground-color 2 background-color 1 highlight.
           05 inner-group.
               10 title-item value "TITLE" line 1 column 1.
       procedure division.
           display title-item.
           stop run.
