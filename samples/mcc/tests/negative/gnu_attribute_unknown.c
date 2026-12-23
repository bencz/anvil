/* MCC implements only the GNU function attributes cold and noreturn. */
__attribute__((always_inline)) static int twice(int x)
{
    return 2 * x;
}

int main(void)
{
    return twice(0);
}
