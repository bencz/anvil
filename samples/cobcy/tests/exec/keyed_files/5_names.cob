      * The indexes of different tables never share a file: cust.dbf's
      * alternate key, cust1.dbf's record key and cust.dat's record key
      * each have their own.
       identification division.
       program-id. keyed-names.
       environment division.
       input-output section.
       file-control.
           select cust assign to "cust.dbf"
               organization is indexed
               access mode is dynamic
               record key is cust-id
               alternate record key is cust-city with duplicates.
           select cust-one assign to "cust1.dbf"
               organization is indexed
               access mode is dynamic
               record key is one-id.
           select cust-dat assign to "cust.dat"
               organization is indexed
               access mode is dynamic
               record key is dat-id.
       data division.
       file section.
       fd cust.
       01 cust-record.
           05 cust-id pic x(3).
           05 cust-city pic x(3).
       fd cust-one.
       01 one-record.
           05 one-id pic x(3).
           05 one-text pic x(3).
       fd cust-dat.
       01 dat-record.
           05 dat-id pic x(3).
           05 dat-text pic x(3).
       procedure division.
           open output cust cust-one cust-dat.
           write cust-record from "C01ROM".
           write cust-record from "C02OSL".
           write one-record from "X01one".
           write dat-record from "D01dat".
           close cust cust-one cust-dat.
           open input cust cust-one cust-dat.
           move "OSL" to cust-city.
           read cust key is cust-city.
           display "cust by city " cust-record.
           move "X01" to one-id.
           read cust-one.
           display "cust1 " one-record.
           move "D01" to dat-id.
           read cust-dat.
           display "cust.dat " dat-record.
           move "C01" to cust-id.
           read cust.
           display "cust by id " cust-record.
           close cust cust-one cust-dat.
           stop run.
