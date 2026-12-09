      * expect: picture '9(18)ppp': more than 18 digit positions
      * Each P of a picture is a digit position toward the 18 an item
      * holds: 9(18)PPP would need 21, P(130)9 131.
       identification division.
       program-id. picture-p-positions.
       data division.
       working-storage section.
       01 scaled pic 9(18)ppp.
       01 small pic p(130)9.
       procedure division.
           display scaled small.
           stop run.
