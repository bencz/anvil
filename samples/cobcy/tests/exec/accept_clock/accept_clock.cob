        identification division.
            program-id. accept-clock.
        environment division.
        data division.
        working-storage section.
            01 today     picture 9(6).
            01 day-num   picture 9(5).
            01 weekday   picture 9.
            01 now       picture 9(8).
            01 month-day picture 9(4).
        procedure division.
            accept today from date.
            accept day-num from day.
            accept weekday from day-of-week.
            accept now from time.
            move today to month-day.
            if month-day > 100 and month-day < 1232 display "date ok".
            if day-num > 1000 display "day ok".
            if weekday > 0 and weekday < 8 display "weekday ok".
            if now < 24000000 display "time ok".
            stop run.
