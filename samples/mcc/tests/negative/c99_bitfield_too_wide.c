/* A bit-field is no wider than its type (C11 6.7.2.1p4). */
struct too_wide {
    unsigned char bits : 9;
};

int main(void) { return 0; }
