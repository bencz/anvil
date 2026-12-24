/* Only an unnamed bit-field may have width zero (C11 6.7.2.1p4). */
struct named_zero {
    int bits : 0;
};

int main(void) { return 0; }
