/* A member has an object type, never a function type (C11 6.7.2.1p3),
 * written directly, through a grouped declarator or through a typedef; the
 * member is left out, so the record lays out without a second error
 * (min-errors: 3, max-errors: 3). */
typedef int callback(void);
struct callbacks {
    int handler(void);
    int (grouped)(int);
    callback through;
    int count;
};
int main(void) { return 0; }
