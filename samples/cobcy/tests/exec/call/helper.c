/* The programs the CALL test calls: BY REFERENCE arguments arrive as
 * pointers to the items (an integer item is an int64_t). */
#include <stdint.h>

void helper_twice(int64_t *value);
void helper_shout(char *text);

void helper_twice(int64_t *value)
{
    *value *= 2;
}

void helper_shout(char *text)
{
    for (int i = 0; i < 5; i++)
        if (text[i] >= 'a' && text[i] <= 'z')
            text[i] = (char)(text[i] - 'a' + 'A');
}
