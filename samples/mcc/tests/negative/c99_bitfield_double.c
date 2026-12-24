/* A bit-field has an integer type (C11 6.7.2.1p5). */
struct floating {
    double d : 3;
};

int main(void) { return 0; }
