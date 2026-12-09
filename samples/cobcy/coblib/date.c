/* The calendar and ACCEPT ... FROM DATE, DAY, DAY-OF-WEEK and TIME. */
#include "numeric.h"

/* Howard Hinnant's days_from_civil / civil_from_days. */
int64_t cob_days_from_civil(int year, int month, int day)
{
    int64_t y = month <= 2 ? year - 1 : year;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t year_of_era = y - era * 400;
    int64_t day_of_year = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
    int64_t day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    return era * 146097 + day_of_era - 719468;
}

void cob_civil_from_days(int64_t days, int *year, int *month, int *day)
{
    days += 719468;
    int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    int64_t day_of_era = days - era * 146097;
    int64_t year_of_era = (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
    int64_t day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    int64_t month_index = (5 * day_of_year + 2) / 153;
    *day = (int)(day_of_year - (153 * month_index + 2) / 5 + 1);
    *month = (int)(month_index < 10 ? month_index + 3 : month_index - 9);
    *year = (int)(year_of_era + era * 400 + (*month <= 2));
}

void cob_accept_from(cob_field *field, int32_t what)
{
    cob_os_time now;
    cob_os_local_time(&now);
    int64_t day_of_year = cob_days_from_civil(now.year, now.month, now.day) - cob_days_from_civil(now.year, 1, 1) + 1;
    int64_t value;
    int digits;
    switch (what) {
    case COB_ACCEPT_DATE:
        value = (int64_t)(now.year % 100) * 10000 + now.month * 100 + now.day;
        digits = 6;
        break;
    case COB_ACCEPT_DATE_YYYYMMDD:
        value = (int64_t)now.year * 10000 + now.month * 100 + now.day;
        digits = 8;
        break;
    case COB_ACCEPT_DAY:
        value = (int64_t)(now.year % 100) * 1000 + day_of_year;
        digits = 5;
        break;
    case COB_ACCEPT_DAY_YYYYDDD:
        value = (int64_t)now.year * 1000 + day_of_year;
        digits = 7;
        break;
    case COB_ACCEPT_DAY_OF_WEEK: {
        /* 1970-01-01 was a Thursday (4). */
        int64_t days = cob_days_from_civil(now.year, now.month, now.day);
        value = (days % 7 + 7 + 3) % 7 + 1;
        digits = 1;
        break;
    }
    default:
        value = (int64_t)now.hour * 1000000 + now.minute * 10000 + now.second * 100 + now.centisecond;
        digits = 8;
        break;
    }
    unsigned char text[8];
    cob_padded_digits((uint64_t)value, digits, text);
    cob_attr attr = {COB_TYPE_NUMERIC_DISPLAY, (uint8_t)digits, 0, 0, 0, NULL};
    cob_field source = {text, &attr, digits};
    cob_move(&source, field);
}
