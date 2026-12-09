      * Several programs in one source: nested programs (a COMMON one
      * called from a program nested deeper, a GLOBAL item), separately
      * compiled programs of the same file with their LINKAGE SECTION and
      * PROCEDURE DIVISION USING (BY REFERENCE, BY CONTENT, BY VALUE),
      * RETURNING, RETURN-CODE, working storage kept between calls, CANCEL,
      * an INITIAL program, CALL of an identifier with ON EXCEPTION, a name
      * that is not a C identifier, and a program compiled on its own
      * (modules/).
       identification division.
       program-id. call-main.
       data division.
       working-storage section.
       01 total pic 9(4) value 10.
       01 increment-item pic 9(4) value 5.
       01 message-text pic x(10) value "hello".
       01 prog-name pic x(12).
       01 result pic s9(4) value 0.
       01 small-number pic 99 value 30.
       01 shared-item pic x(6) value "shared" global.
       procedure division.
           call "add-to" using total by content increment-item.
           display "total " total " increment " increment-item.
           call "counter-prog".
           call "counter-prog".
           call "counter-prog".
           cancel "counter-prog".
           call "counter-prog".
           call "initial-prog".
           call "initial-prog".
           move "add-to" to prog-name.
           call prog-name using total increment-item.
           display "dynamic total " total " increment " increment-item.
           move "no-such-prog" to prog-name.
           call prog-name
               on exception display "no program"
               not on exception display "wrong"
           end-call.
           call "returns-value" returning result.
           display "returned " result.
           call "show-global".
           call "nested-outer".
           call "sub-prog".
           call "by-value-prog" using by value 7 small-number.
           display "return-code " return-code.
           call "external-sub" using message-text.
           display message-text.
           move 0 to return-code.
           stop run.

       identification division.
       program-id. show-global.
       procedure division.
           display "global " shared-item.
           exit program.
       end program show-global.

       identification division.
       program-id. nested-outer.
       procedure division.
           display "nested outer".
           call "nested-inner".
           call "sibling-common".
           goback.

       identification division.
       program-id. nested-inner.
       procedure division.
           display "nested inner".
           call "sibling-common".
           goback.
       end program nested-inner.
       end program nested-outer.

       identification division.
       program-id. sibling-common is common.
       procedure division.
           display "common program".
           goback.
       end program sibling-common.
       end program call-main.

       identification division.
       program-id. add-to.
       data division.
       linkage section.
       01 amount pic 9(4).
       01 step pic 9(4).
       procedure division using amount step.
           add step to amount.
           move 0 to step.
           goback.
       end program add-to.

       identification division.
       program-id. counter-prog.
       data division.
       working-storage section.
       01 calls pic 9 value 0.
       procedure division.
           add 1 to calls.
           display "counter " calls.
           exit program.
       end program counter-prog.

       identification division.
       program-id. initial-prog is initial program.
       data division.
       working-storage section.
       01 calls pic 9 value 0.
       procedure division.
           add 1 to calls.
           display "initial " calls.
           goback.
       end program initial-prog.

       identification division.
       program-id. returns-value.
       data division.
       linkage section.
       01 answer pic s9(4) comp-5.
       procedure division returning answer.
           move 42 to answer.
           goback.
       end program returns-value.

       identification division.
       program-id. sub-prog.
       procedure division.
           display "sub-prog called".
           goback.
       end program sub-prog.

       identification division.
       program-id. by-value-prog.
       data division.
       linkage section.
       01 first-value pic s9(9) comp-5.
       01 second-value pic s9(9) comp-5.
       procedure division using by value first-value second-value.
           display "by value " first-value " " second-value.
           move 3 to return-code.
           goback.
       end program by-value-prog.
