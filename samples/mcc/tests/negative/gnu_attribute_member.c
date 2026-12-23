/* cold names a function that rarely runs, not a member. */
struct counter {
    __attribute__((cold)) int value;
};

int main(void)
{
    struct counter c = {0};
    return c.value;
}
