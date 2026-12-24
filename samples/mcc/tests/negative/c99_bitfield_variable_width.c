/* A bit-field width is an integer constant expression (C11 6.7.2.1p4). */
int width = 3;
struct variable {
    int bits : width;
};

int main(void) { return 0; }
