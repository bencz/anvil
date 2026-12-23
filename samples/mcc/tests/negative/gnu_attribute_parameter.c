/* cold names a function that rarely runs, not a parameter. */
static int twice(__attribute__((cold)) int x)
{
    return 2 * x;
}

int main(void)
{
    return twice(0);
}
