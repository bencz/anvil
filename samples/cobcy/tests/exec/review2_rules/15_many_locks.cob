      * Every file closed WITH LOCK stays locked, however many there
      * are (here 70): a new OPEN of the last one is status 38.
       identification division.
       program-id. review-many-locks.
       environment division.
       input-output section.
       file-control.
           select lock-01 assign to "lock01.dat"
               file status is lock-status.
           select lock-02 assign to "lock02.dat"
               file status is lock-status.
           select lock-03 assign to "lock03.dat"
               file status is lock-status.
           select lock-04 assign to "lock04.dat"
               file status is lock-status.
           select lock-05 assign to "lock05.dat"
               file status is lock-status.
           select lock-06 assign to "lock06.dat"
               file status is lock-status.
           select lock-07 assign to "lock07.dat"
               file status is lock-status.
           select lock-08 assign to "lock08.dat"
               file status is lock-status.
           select lock-09 assign to "lock09.dat"
               file status is lock-status.
           select lock-10 assign to "lock10.dat"
               file status is lock-status.
           select lock-11 assign to "lock11.dat"
               file status is lock-status.
           select lock-12 assign to "lock12.dat"
               file status is lock-status.
           select lock-13 assign to "lock13.dat"
               file status is lock-status.
           select lock-14 assign to "lock14.dat"
               file status is lock-status.
           select lock-15 assign to "lock15.dat"
               file status is lock-status.
           select lock-16 assign to "lock16.dat"
               file status is lock-status.
           select lock-17 assign to "lock17.dat"
               file status is lock-status.
           select lock-18 assign to "lock18.dat"
               file status is lock-status.
           select lock-19 assign to "lock19.dat"
               file status is lock-status.
           select lock-20 assign to "lock20.dat"
               file status is lock-status.
           select lock-21 assign to "lock21.dat"
               file status is lock-status.
           select lock-22 assign to "lock22.dat"
               file status is lock-status.
           select lock-23 assign to "lock23.dat"
               file status is lock-status.
           select lock-24 assign to "lock24.dat"
               file status is lock-status.
           select lock-25 assign to "lock25.dat"
               file status is lock-status.
           select lock-26 assign to "lock26.dat"
               file status is lock-status.
           select lock-27 assign to "lock27.dat"
               file status is lock-status.
           select lock-28 assign to "lock28.dat"
               file status is lock-status.
           select lock-29 assign to "lock29.dat"
               file status is lock-status.
           select lock-30 assign to "lock30.dat"
               file status is lock-status.
           select lock-31 assign to "lock31.dat"
               file status is lock-status.
           select lock-32 assign to "lock32.dat"
               file status is lock-status.
           select lock-33 assign to "lock33.dat"
               file status is lock-status.
           select lock-34 assign to "lock34.dat"
               file status is lock-status.
           select lock-35 assign to "lock35.dat"
               file status is lock-status.
           select lock-36 assign to "lock36.dat"
               file status is lock-status.
           select lock-37 assign to "lock37.dat"
               file status is lock-status.
           select lock-38 assign to "lock38.dat"
               file status is lock-status.
           select lock-39 assign to "lock39.dat"
               file status is lock-status.
           select lock-40 assign to "lock40.dat"
               file status is lock-status.
           select lock-41 assign to "lock41.dat"
               file status is lock-status.
           select lock-42 assign to "lock42.dat"
               file status is lock-status.
           select lock-43 assign to "lock43.dat"
               file status is lock-status.
           select lock-44 assign to "lock44.dat"
               file status is lock-status.
           select lock-45 assign to "lock45.dat"
               file status is lock-status.
           select lock-46 assign to "lock46.dat"
               file status is lock-status.
           select lock-47 assign to "lock47.dat"
               file status is lock-status.
           select lock-48 assign to "lock48.dat"
               file status is lock-status.
           select lock-49 assign to "lock49.dat"
               file status is lock-status.
           select lock-50 assign to "lock50.dat"
               file status is lock-status.
           select lock-51 assign to "lock51.dat"
               file status is lock-status.
           select lock-52 assign to "lock52.dat"
               file status is lock-status.
           select lock-53 assign to "lock53.dat"
               file status is lock-status.
           select lock-54 assign to "lock54.dat"
               file status is lock-status.
           select lock-55 assign to "lock55.dat"
               file status is lock-status.
           select lock-56 assign to "lock56.dat"
               file status is lock-status.
           select lock-57 assign to "lock57.dat"
               file status is lock-status.
           select lock-58 assign to "lock58.dat"
               file status is lock-status.
           select lock-59 assign to "lock59.dat"
               file status is lock-status.
           select lock-60 assign to "lock60.dat"
               file status is lock-status.
           select lock-61 assign to "lock61.dat"
               file status is lock-status.
           select lock-62 assign to "lock62.dat"
               file status is lock-status.
           select lock-63 assign to "lock63.dat"
               file status is lock-status.
           select lock-64 assign to "lock64.dat"
               file status is lock-status.
           select lock-65 assign to "lock65.dat"
               file status is lock-status.
           select lock-66 assign to "lock66.dat"
               file status is lock-status.
           select lock-67 assign to "lock67.dat"
               file status is lock-status.
           select lock-68 assign to "lock68.dat"
               file status is lock-status.
           select lock-69 assign to "lock69.dat"
               file status is lock-status.
           select lock-70 assign to "lock70.dat"
               file status is lock-status.
       data division.
       file section.
       fd lock-01.
       01 lock-record-01 pic x.
       fd lock-02.
       01 lock-record-02 pic x.
       fd lock-03.
       01 lock-record-03 pic x.
       fd lock-04.
       01 lock-record-04 pic x.
       fd lock-05.
       01 lock-record-05 pic x.
       fd lock-06.
       01 lock-record-06 pic x.
       fd lock-07.
       01 lock-record-07 pic x.
       fd lock-08.
       01 lock-record-08 pic x.
       fd lock-09.
       01 lock-record-09 pic x.
       fd lock-10.
       01 lock-record-10 pic x.
       fd lock-11.
       01 lock-record-11 pic x.
       fd lock-12.
       01 lock-record-12 pic x.
       fd lock-13.
       01 lock-record-13 pic x.
       fd lock-14.
       01 lock-record-14 pic x.
       fd lock-15.
       01 lock-record-15 pic x.
       fd lock-16.
       01 lock-record-16 pic x.
       fd lock-17.
       01 lock-record-17 pic x.
       fd lock-18.
       01 lock-record-18 pic x.
       fd lock-19.
       01 lock-record-19 pic x.
       fd lock-20.
       01 lock-record-20 pic x.
       fd lock-21.
       01 lock-record-21 pic x.
       fd lock-22.
       01 lock-record-22 pic x.
       fd lock-23.
       01 lock-record-23 pic x.
       fd lock-24.
       01 lock-record-24 pic x.
       fd lock-25.
       01 lock-record-25 pic x.
       fd lock-26.
       01 lock-record-26 pic x.
       fd lock-27.
       01 lock-record-27 pic x.
       fd lock-28.
       01 lock-record-28 pic x.
       fd lock-29.
       01 lock-record-29 pic x.
       fd lock-30.
       01 lock-record-30 pic x.
       fd lock-31.
       01 lock-record-31 pic x.
       fd lock-32.
       01 lock-record-32 pic x.
       fd lock-33.
       01 lock-record-33 pic x.
       fd lock-34.
       01 lock-record-34 pic x.
       fd lock-35.
       01 lock-record-35 pic x.
       fd lock-36.
       01 lock-record-36 pic x.
       fd lock-37.
       01 lock-record-37 pic x.
       fd lock-38.
       01 lock-record-38 pic x.
       fd lock-39.
       01 lock-record-39 pic x.
       fd lock-40.
       01 lock-record-40 pic x.
       fd lock-41.
       01 lock-record-41 pic x.
       fd lock-42.
       01 lock-record-42 pic x.
       fd lock-43.
       01 lock-record-43 pic x.
       fd lock-44.
       01 lock-record-44 pic x.
       fd lock-45.
       01 lock-record-45 pic x.
       fd lock-46.
       01 lock-record-46 pic x.
       fd lock-47.
       01 lock-record-47 pic x.
       fd lock-48.
       01 lock-record-48 pic x.
       fd lock-49.
       01 lock-record-49 pic x.
       fd lock-50.
       01 lock-record-50 pic x.
       fd lock-51.
       01 lock-record-51 pic x.
       fd lock-52.
       01 lock-record-52 pic x.
       fd lock-53.
       01 lock-record-53 pic x.
       fd lock-54.
       01 lock-record-54 pic x.
       fd lock-55.
       01 lock-record-55 pic x.
       fd lock-56.
       01 lock-record-56 pic x.
       fd lock-57.
       01 lock-record-57 pic x.
       fd lock-58.
       01 lock-record-58 pic x.
       fd lock-59.
       01 lock-record-59 pic x.
       fd lock-60.
       01 lock-record-60 pic x.
       fd lock-61.
       01 lock-record-61 pic x.
       fd lock-62.
       01 lock-record-62 pic x.
       fd lock-63.
       01 lock-record-63 pic x.
       fd lock-64.
       01 lock-record-64 pic x.
       fd lock-65.
       01 lock-record-65 pic x.
       fd lock-66.
       01 lock-record-66 pic x.
       fd lock-67.
       01 lock-record-67 pic x.
       fd lock-68.
       01 lock-record-68 pic x.
       fd lock-69.
       01 lock-record-69 pic x.
       fd lock-70.
       01 lock-record-70 pic x.
       working-storage section.
       01 lock-status pic xx.
       procedure division.
           open output lock-01.
           close lock-01 with lock.
           open output lock-02.
           close lock-02 with lock.
           open output lock-03.
           close lock-03 with lock.
           open output lock-04.
           close lock-04 with lock.
           open output lock-05.
           close lock-05 with lock.
           open output lock-06.
           close lock-06 with lock.
           open output lock-07.
           close lock-07 with lock.
           open output lock-08.
           close lock-08 with lock.
           open output lock-09.
           close lock-09 with lock.
           open output lock-10.
           close lock-10 with lock.
           open output lock-11.
           close lock-11 with lock.
           open output lock-12.
           close lock-12 with lock.
           open output lock-13.
           close lock-13 with lock.
           open output lock-14.
           close lock-14 with lock.
           open output lock-15.
           close lock-15 with lock.
           open output lock-16.
           close lock-16 with lock.
           open output lock-17.
           close lock-17 with lock.
           open output lock-18.
           close lock-18 with lock.
           open output lock-19.
           close lock-19 with lock.
           open output lock-20.
           close lock-20 with lock.
           open output lock-21.
           close lock-21 with lock.
           open output lock-22.
           close lock-22 with lock.
           open output lock-23.
           close lock-23 with lock.
           open output lock-24.
           close lock-24 with lock.
           open output lock-25.
           close lock-25 with lock.
           open output lock-26.
           close lock-26 with lock.
           open output lock-27.
           close lock-27 with lock.
           open output lock-28.
           close lock-28 with lock.
           open output lock-29.
           close lock-29 with lock.
           open output lock-30.
           close lock-30 with lock.
           open output lock-31.
           close lock-31 with lock.
           open output lock-32.
           close lock-32 with lock.
           open output lock-33.
           close lock-33 with lock.
           open output lock-34.
           close lock-34 with lock.
           open output lock-35.
           close lock-35 with lock.
           open output lock-36.
           close lock-36 with lock.
           open output lock-37.
           close lock-37 with lock.
           open output lock-38.
           close lock-38 with lock.
           open output lock-39.
           close lock-39 with lock.
           open output lock-40.
           close lock-40 with lock.
           open output lock-41.
           close lock-41 with lock.
           open output lock-42.
           close lock-42 with lock.
           open output lock-43.
           close lock-43 with lock.
           open output lock-44.
           close lock-44 with lock.
           open output lock-45.
           close lock-45 with lock.
           open output lock-46.
           close lock-46 with lock.
           open output lock-47.
           close lock-47 with lock.
           open output lock-48.
           close lock-48 with lock.
           open output lock-49.
           close lock-49 with lock.
           open output lock-50.
           close lock-50 with lock.
           open output lock-51.
           close lock-51 with lock.
           open output lock-52.
           close lock-52 with lock.
           open output lock-53.
           close lock-53 with lock.
           open output lock-54.
           close lock-54 with lock.
           open output lock-55.
           close lock-55 with lock.
           open output lock-56.
           close lock-56 with lock.
           open output lock-57.
           close lock-57 with lock.
           open output lock-58.
           close lock-58 with lock.
           open output lock-59.
           close lock-59 with lock.
           open output lock-60.
           close lock-60 with lock.
           open output lock-61.
           close lock-61 with lock.
           open output lock-62.
           close lock-62 with lock.
           open output lock-63.
           close lock-63 with lock.
           open output lock-64.
           close lock-64 with lock.
           open output lock-65.
           close lock-65 with lock.
           open output lock-66.
           close lock-66 with lock.
           open output lock-67.
           close lock-67 with lock.
           open output lock-68.
           close lock-68 with lock.
           open output lock-69.
           close lock-69 with lock.
           open output lock-70.
           close lock-70 with lock.
           open input lock-70.
           display "open of the last locked file " lock-status.
           stop run.
