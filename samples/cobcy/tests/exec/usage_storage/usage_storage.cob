      * Every USAGE stores its bytes as COBOL lays them out, the same on
      * every target: zoned decimal with each sign form, big-endian binary
      * sized by digits, packed decimal, implied decimal point and scaling
      * positions.  The record is written to a sequential file as it is.
       identification division.
       program-id. usage-storage.
       environment division.
       input-output section.
       file-control.
           select usage-file assign to "usage.dat".
       data division.
       file section.
       fd usage-file.
       01 usage-line pic x(48).
       working-storage section.
       01 rec.
           05 d-unsigned  pic 9(4) value 1234.
           05 d-trailing  pic s9(3) value -123.
           05 d-leading   pic s9(3) sign leading value -123.
           05 d-trail-sep pic s9(3) sign trailing separate value -45.
           05 d-lead-sep  pic s9(3) sign is leading separate character
                          value 45.
           05 b-short     pic s9(4) binary value -2.
           05 b-int       pic 9(9) comp value 305419896.
           05 b-long      pic s9(18) comp-4 value -1.
           05 p-odd       pic s9(5) comp-3 value -12345.
           05 p-even      pic 9(4) packed-decimal value 1234.
           05 p-pos       pic s9(3) computational-3 value 7.
           05 v-scaled    pic 9(3)v99 value 12.5.
           05 p-scaled    pic 99ppp value 12000.
           05 filler      pic x value "|".
       01 native-items.
           05 n-short     pic s9(4) comp-5 value -2.
           05 n-long      pic 9(12) comp-5 value 123456789012.
           05 n-float     comp-1 value 1.5.
           05 n-double    comp-2 value -0.25.
       01 shown pic -(15)9.99.
       procedure division.
           open output usage-file.
           write usage-line from rec.
           close usage-file.
           display "sizes ", function length(rec) " "
                   function length(native-items).
           move d-trailing to shown.
           display "d-trailing " shown.
           move d-leading to shown.
           display "d-leading  " shown.
           move d-trail-sep to shown.
           display "trail-sep  " shown.
           move d-lead-sep to shown.
           display "lead-sep   " shown.
           move b-short to shown.
           display "b-short    " shown.
           move b-int to shown.
           display "b-int      " shown.
           move b-long to shown.
           display "b-long     " shown.
           move p-odd to shown.
           display "p-odd      " shown.
           move p-even to shown.
           display "p-even     " shown.
           move v-scaled to shown.
           display "v-scaled   " shown.
           move p-scaled to shown.
           display "p-scaled   " shown.
           add 1 to p-scaled.
           move p-scaled to shown.
           display "p-scaled+1 " shown.
           move n-short to shown.
           display "n-short    " shown.
           add 1 to n-long.
           move n-long to shown.
           display "n-long     " shown.
           move n-float to shown.
           display "n-float    " shown.
           move n-double to shown.
           display "n-double   " shown.
           display "displayed: " d-trailing " " d-lead-sep " " b-short
                   " " p-odd " " n-short " " n-float " " n-double.
           stop run.
