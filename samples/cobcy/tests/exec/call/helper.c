/* The programs the CALL test calls: BY REFERENCE arguments arrive as
 * pointers to the items' storage (a PIC 9(4) item is four digit
 * characters, a COMP-5 PIC S9(9) item a native int32_t); BY VALUE ones as
 * integers.  The result becomes the caller's RETURN-CODE. */
#include <stdint.h>

int helper_twice(char *digits);
int helper_shout(char *text);
int helper_add(int32_t *total, int32_t amount);

int helper_twice(char *digits)
{
    int value = 0;
    for (int i = 0; i < 4; i++)
        value = value * 10 + (digits[i] - '0');
    value = value * 2 % 10000;
    for (int i = 3; i >= 0; i--) {
        digits[i] = (char)('0' + value % 10);
        value /= 10;
    }
    return 0;
}

int helper_shout(char *text)
{
    for (int i = 0; i < 5; i++)
        if (text[i] >= 'a' && text[i] <= 'z')
            text[i] = (char)(text[i] - 'a' + 'A');
    return 0;
}

int helper_add(int32_t *total, int32_t amount)
{
    *total += amount;
    return *total > 100 ? 1 : 0;
}
