/* After second.c: struct record with other members is another type, so
 * this declaration of second.c's object conflicts (C11 6.2.7p1, p2). */
struct record {
    int a;
    long b;
};

extern struct record shared;
