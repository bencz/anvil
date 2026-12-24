/* A bit-field has no address (C11 6.5.3.2p1). */
struct flags {
    unsigned bit : 1;
};

int main(void)
{
    struct flags f = { 1 };
    unsigned *p = &f.bit;
    return (int)*p;
}
