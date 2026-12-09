000100* Reference format: sequence numbers in columns 1-6 and an        FIXTEST
000200* identification area in columns 73-80 on every line.             FIXTEST
000300 IDENTIFICATION DIVISION.                                         FIXTEST
000400 PROGRAM-ID. SOURCE-FIXED.                                        FIXTEST
000500 AUTHOR. O'NEIL, WHO WRITES "QUOTES" IN COMMENT ENTRIES.          FIXTEST
000600     A SECOND LINE OF THE AUTHOR ENTRY.                           FIXTEST
000700 INSTALLATION. NOWHERE.                                           FIXTEST
000800 DATE-WRITTEN. 1990-08-13.                                        FIXTEST
000900 DATE-COMPILED.                                                   FIXTEST
001000 SECURITY. NONE.                                                  FIXTEST
001100 REMARKS. COBOL-74 REMARKS ARE SKIPPED AS WELL.                   FIXTEST
001200 ENVIRONMENT DIVISION.                                            FIXTEST
001300 CONFIGURATION SECTION.                                           FIXTEST
001400 SOURCE-COMPUTER. ANY-COMPUTER.                                   FIXTEST
001500 OBJECT-COMPUTER. ANY-COMPUTER.                                   FIXTEST
001600 DATA DIVISION.                                                   FIXTEST
001700 WORKING-STORAGE SECTION.                                         FIXTEST
001800 01  LONG-TEXT PIC X(70) VALUE "THIS LITERAL STARTS ON ONE LINE ANDFIXTEST
001900-    "ENDS ON THE NEXT".                                          FIXTEST
002000 01  COUNTER   PIC 9(4) VALUE 7.                                  FIXTEST
002100 COPY "fixed-record.cpy".                                         FIXTEST
002200 COPY fixed-names REPLACING ==:PFX:== BY ==CUSTOMER==             FIXTEST
002300                            LEADING ==OLD-== BY ==NEW-==.         FIXTEST
002400 PROCEDURE DIVISION.                                              FIXTEST
002500 MAIN-PARAGRAPH.                                                  FIXTEST
002600     DISPLAY LONG-TEXT.                                           FIXTEST
002700     ADD 1 TO COUN                                                FIXTEST
002800-              TER.                                               FIXTEST
002900     DISPLAY "COUNTER " COUNTER.                                  FIXTEST
003000D    DISPLAY "A DEBUGGING LINE IS A COMMENT HERE".                FIXTEST
003100/ A PAGE-EJECT COMMENT LINE.                                      FIXTEST
003200     DISPLAY "FLOATING COMMENT" *> THIS IS IGNORED                FIXTEST
003300     .                                                            FIXTEST
003400     MOVE "ABC" TO REC-TEXT.                                      FIXTEST
003500     DISPLAY REC-TEXT REC-NUMBER.                                 FIXTEST
003600     MOVE 42 TO CUSTOMER-ID.                                      FIXTEST
003700     MOVE "SMITH" TO NEW-NAME.                                    FIXTEST
003800     DISPLAY CUSTOMER-ID " " NEW-NAME.                            FIXTEST
003900 REPLACE ==SHOW-IT== BY ==DISPLAY "REPLACED"==.                   FIXTEST
004000     SHOW-IT.                                                     FIXTEST
004100 REPLACE OFF.                                                     FIXTEST
004200     STOP RUN.                                                    FIXTEST
