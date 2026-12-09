      * An EVALUATE subject that is a function result (here reference
      * modified) is kept by the statement: the field slots a WHEN body
      * reuses and the ring of 32 function results that many WHEN
      * objects calling functions turn do not change it.
       identification division.
       program-id. review-evaluate-function.
       data division.
       working-storage section.
       01 person-name pic x(6) value "xyzabc".
       01 codes.
           05 code-item pic x(3) occurs 2 value "QQQ".
       01 i pic 9 value 1.
       procedure division.
           evaluate function upper-case (person-name) (1:3)
               when "ABC" display "abc"
               when code-item (i) display "compared with itself"
               when other display "neither: XYZ"
           end-evaluate.
           evaluate function upper-case (person-name) (1:3)
               when function lower-case ("A00") display "00"
               when function lower-case ("A01") display "01"
               when function lower-case ("A02") display "02"
               when function lower-case ("A03") display "03"
               when function lower-case ("A04") display "04"
               when function lower-case ("A05") display "05"
               when function lower-case ("A06") display "06"
               when function lower-case ("A07") display "07"
               when function lower-case ("A08") display "08"
               when function lower-case ("A09") display "09"
               when function lower-case ("A10") display "10"
               when function lower-case ("A11") display "11"
               when function lower-case ("A12") display "12"
               when function lower-case ("A13") display "13"
               when function lower-case ("A14") display "14"
               when function lower-case ("A15") display "15"
               when function lower-case ("A16") display "16"
               when function lower-case ("A17") display "17"
               when function lower-case ("A18") display "18"
               when function lower-case ("A19") display "19"
               when function lower-case ("A20") display "20"
               when function lower-case ("A21") display "21"
               when function lower-case ("A22") display "22"
               when function lower-case ("A23") display "23"
               when function lower-case ("A24") display "24"
               when function lower-case ("A25") display "25"
               when function lower-case ("A26") display "26"
               when function lower-case ("A27") display "27"
               when function lower-case ("A28") display "28"
               when function lower-case ("A29") display "29"
               when function lower-case ("A30") display "30"
               when function lower-case ("A31") display "31"
               when function lower-case ("A32") display "32"
               when function lower-case ("A33") display "33"
               when function lower-case ("A34") display "34"
               when function lower-case ("A35") display "35"
               when function lower-case ("A36") display "36"
               when function lower-case ("A37") display "37"
               when function lower-case ("A38") display "38"
               when function lower-case ("A39") display "39"
               when "XYZ" display "XYZ after 40 function calls"
               when other display "the subject was lost"
           end-evaluate.
           stop run.
