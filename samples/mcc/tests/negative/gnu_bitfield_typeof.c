/* typeof takes no bit-field, as in GCC and Clang. */
struct flags {
    unsigned bit : 1;
};

int main(void)
{
    struct flags f = { 1 };
    __typeof__(f.bit) copy = f.bit;
    return (int)copy;
}
