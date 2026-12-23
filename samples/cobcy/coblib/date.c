/* ACCEPT ... FROM DATE, DAY, DAY-OF-WEEK and TIME. */
#include "numeric.h"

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
