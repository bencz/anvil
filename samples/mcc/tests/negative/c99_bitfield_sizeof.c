/* sizeof takes no bit-field (C11 6.5.3.4p1). */
struct flags {
    unsigned bit : 1;
};

int main(void)
{
    struct flags f = { 1 };
    return (int)sizeof f.bit;
}
