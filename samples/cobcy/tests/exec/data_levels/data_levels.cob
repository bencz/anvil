        identification division.
            program-id. data-levels.
        environment division.
        data division.
        working-storage section.
        01 grp.
            05 part-a     picture 99 value is 12.
            05 part-b.
                10 part-b1  picture xx value is "ab".
                10 part-b2  picture x value is "c".
            05 part-c     picture 9 value is 7.
        77 standalone   picture 9(4) value is 4321.
        01 after-grp.
            05 last-x     picture x(3) value is "end".
        procedure division.
            display "[", grp, "]".
            display "[", standalone, "]".
            display "[", after-grp, "]".
            stop run.
